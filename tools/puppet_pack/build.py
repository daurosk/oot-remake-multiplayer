"""Builds the co-op puppet actor packs from the user's own romfs.

    python -m puppet_pack.build --romfs <extracted romfs> --mod-dir <mod folder>
    python -m puppet_pack.build --romfs <extracted romfs> --user-dir <emulator user folder>

Writes, under <mod folder>/romfs:
  Pack/Actor/CoopPuppet_Child.pack.zs, Pack/Actor/CoopPuppet_Adult.pack.zs
  RSDB/ActorInfo.Product.<v>.rstbl.byml.zs        (game table plus two rows)
  RSDB/GameActorInfo.Product.<v>.rstbl.byml.zs    (game table plus two rows)
  ELink2/elink2.Product.<v>.belnk.zs                (game file plus the weapon-look keys, weapon_looks.py)
  Effect/EffectFileInfo.Product.<v>.<gfx>.byml.zs   (game file plus the element looks' effect files, always loaded)
  System/Resource/ResourceSizeTable.Product.<v>.<platform>.rsizetable.zs (plus new entries)
and <mod folder>/coop_puppet.json describing what it made, and <mod folder>/coop_rooms.txt:
where each dungeon room's placements stand (dungeon_rooms.py; the hook guesses a player's room
from it, issue 145).

The puppets keep Link's sound components (docs/puppet.md, Sound); --no-sound leaves them out.

--skin ID=FOLDER (any number) also makes a puppet per age from a character model mod
(CoopPuppet_<age>_Skin_<ID>, skin.py); --test-skin ID gives every puppet that model (a test with
a hook that knows no skins).

Everything is made from the files in --romfs; nothing from the game is in this tool.
The input is never changed, and the tables are always rebuilt from the game's own
copies, so running the tool again gives the same result.
"""
import argparse
import copy
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import tempfile
import time
import types

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import merge_tables  # noqa: E402
from . import parts  # noqa: E402  (the make's parts and their store, design-pack-parts-0144)
from . import elink, weapon_looks  # noqa: E402  (design-trial-weapon-looks-0144 P1)
from . import power_looks  # noqa: E402  (design-trial-powers-0152 P1a)
from . import ainb, asb_carry, banner_wide, bfres, byml, coop_models, longpath, native_copy, charsel_ui, coop_chat, coop_menu, coop_talk, dumpcheck, dungeon_rooms, enemy_forms, spirit_fairy, form_icons, form_swap_ui, hud, look_cap, look_items, look_live, look_metal, map_captures, map_icons, msbt, nup, pause_menu, pick_icons, rogue_ui, rstb, sarc, skin, talk_marks, title_menu, tunic, tunic_extra, ui_pack, voice_cache, zs  # noqa: E402

TITLE_ID = "0400486024DEC000"
DEFAULT_MOD_NAME = "coop-puppet"
VARIANTS = ("Child", "Adult")
PACK_DICT = "pack.zsdic"
CARRY_AS_DICT = "zs.zsdic"  # the AS roots' dictionary (AS/Player_Child.root.asb.zs)

# Components taken from the player's own ActorParam: what it takes to draw Link, play
# his AS commands and wear his equipment. EquipmentUserRef brings the player's
# EquipmentUserParam chain, whose BlackboardTableRef names the EquipmentUser_* slots
# (as Player_Event has it, without the player's BlackboardRef). Everything else of the
# player (input, camera, physics, life, the `Player` actor name) is left out.
KEEP_COMPONENTS = (
    "ASInfoRef",
    "ASOptimize",
    "ASRef",
    "AnimationRef",
    "BoneBindRef",
    "EquipmentUserRef",
    "LODRef",
    "LocalDepthShadowRef",
    "ModelBindRef",
    "ModelInfoRef",
)

# Sound (issue 131): the player's AS node events (AnimationEvent/AsNode/Player_*.root.baev:
# `AtSound`, `Voice`, `ChangeSeFloorContact`) fire on the actor's SLink user, and the
# footstep component plays the steps from the feet bones. The puppet runs the same AS, so
# with these and the ActorInfo `SLinkUserName` its own animation plays Link's sounds at the
# puppet. `--no-sound` leaves them out (the pack as before).
SOUND_COMPONENTS = ("SLinkRef", "SoundFootStepRef")

# Effects (row 310, docs/puppet.md "Link effects"): the player's ELink param and the ActorInfo
# `ELinkUserName` give the puppet its own ELink user, on which the module starts the effects the
# other player's game starts on its Link (LINK_EFFECT: spin charge, sword trail, Din's Fire, Nayru's
# Love), bound to the puppet's own bones. `--no-effects` leaves them out (the pack before row 310).
EFFECT_COMPONENTS = ("ELinkRef",)
EFFECT_INFO_FIELDS = ("ELinkUserName",)

# The player's footstep param has `ProcType` Player (murmur3 hash 145979025): the steps are
# worked out by the player's own code, which the puppet does not run, and `IsUseRayCast` casts
# from the leg bones for the floor. Dark Link (Enemy_MiddleBoss_DarkLink), the game's own copy of
# Link, takes the player's footstep param as its $parent and changes exactly these three:
# ProcType None (murmur3 3069107721), no ray cast, no grass. The puppet gets its own file with the
# same changes, $parent the player's variant file (issue 131, puppet-sound-2). `--player-footsteps`
# keeps the player's file (the older pack).
FOOTSTEP_PROC_NONE = 3069107721
FOOTSTEP_OVERRIDES = {"IsEnableGrass": False, "IsUseRayCast": False, "ProcType": byml.UInt(FOOTSTEP_PROC_NONE)}
FOOTSTEP_DIR = "Component/SoundFootStepParam/"
# `--sound-user NAME` (test switch): the puppet's sounds go to another actor's SLink user, through
# its own SLink param and its ActorInfo row, e.g. Enemy_MiddleBoss_DarkLink if the Player_* users
# turn out to play only as the listener's own sounds. NAME must be some row's SLinkUserName.
SLINK_DIR = "Component/SLink/"
# The player's XLink param (issue 131, puppet-looks): its PropertyTableListRef names the Player,
# FootStep and HitReaction property tables (RSDB XLinkPropertyTableList), the properties Link's SLink
# user reads: which foot (FootStep's foot enum), the weapon kind, the slope and so on. The shared
# ActorBasic param of FIXED_COMPONENTS has only Common, ActorBasic and WettingRate, so the puppet's
# sound user found none of them. With sound the puppet keeps the player's XLinkRef; the property
# values stay at their defaults (the player's own code sets them). `--basic-xlink` (test switch)
# builds the older pack with ActorBasic.
SLINK_SUFFIX = ".engine__component__SLinkParam.bgyml"
FOOTSTEP_SUFFIX = ".game__component__SoundFootStepParam.bgyml"

# Perception (issues 150 and 178): an enemy picks its target with the game's own perception search
# (AI modules EnemyCommmon.PerceptionTargetSearchAndSet and Common.MinimumPerceptionSetTarget: Gohma's
# wander and hanging battle, her eggs' hatch). It finds actors that emit perception (PerceptionEmitterRef)
# of an affiliation the enemy targets (Gohma's and her eggs' AffiliationParam EnemyCommon: TargetAffiliations
# Player, murmur3 145979025). The player has both; a puppet had neither, so a boss and its eggs in a game
# only ever went for that game's own Link. The puppet keeps the player's AffiliationRef (DefaultAffiliation
# Player) and gets a PerceptionEmitter of its own: the player's file without its AdvancedEmitters (AimTerror,
# worked by the player's own aiming code). Every perception emitter in the game has a Physics component; the
# puppet gets the one of InterestSpotActor, a logic-only emitter whose controller set is empty (no body: the
# puppet still collides with nothing).
# Was OFF for 0.11 (own-look-2, lane1 2026-11-15): with the emitter on, a game crashes ~8 s after the save
# loads when a child puppet wears a gear copy (Weapon_Sword_Kokiri_Look1) and holds the slingshot (guest null
# read 0x7d8, lr 0x82deeef8; the slingshot actor in x19). The same pack built without it plays on. Cause (perception-a,
# from the lane logs: every crashed game had no 'puppet guard' line, every game that played on had one): the
# perception's Physics fills the puppet's component slot 10, so Hookshot patch 0002's guard, which arms the null page
# when slot 10 is missing, never runs; the game's later read of the puppet's missing Player component faults. The
# module now arms the page itself before its first puppet (hookshot/src/coop_null_page.h, no game rebuild) and makes
# the quiet copies everywhere when it cannot. ON by default since the lane proof (perception-on-a, 2026-11-16: module
# with the null page + this pack, 9 lane-1 runs: gear copies and colours, held items, slingshot and tools, a scene
# change, a player leaving/crashing/rejoining, a downed player, a chase, Queen Gohma; no crash, every game armed the
# page; Gohma, her larvae and other enemies turned to the other player when nearer). `--no-perception` turns it off.
# Guards (review-boss-sync must-fix): the stealth guards (AffiliationParam NpcSecurityGuard: the castle's child
# soldiers, the Gerudo) target Player too, and their AI (NpcSecurityGuard.SetIsObserve) takes any perceived
# emitter of affiliation Player as Link: a puppet in view would catch this game's Link. Nothing in the data keeps
# them apart from the enemies: every enemy targets only Player, and the guards' sight filter
# (PerceptionFilterNone, Phive/Config/PhiveConfig.byml mask 0x41803FFF) takes the PerceptionPlayer sub-layer that
# the enemies' (PerceptionFilterPlayerOnly, mask 2) take alone. So each puppet also has a QUIET copy without the
# perception (quiet_name: CoopPuppet_ChildQuiet, CoopPuppet_ChildQuiet_Red), and the manifest lists the scenes
# whose placements have a stealth guard (guard_scenes: "quiet_scenes"); the hook makes the quiet puppets there
# (coop_puppet.cpp Planner::ActorFor). `--no-perception` builds the pack before this (no perception, no copies).
PERCEPTION_SOURCE = "InterestSpotActor"
PERCEPTION_PHYSICS = "Component/Physics/InterestSpotActor.engine__component__PhysicsParam.bgyml"
PERCEPTION_CONTROLLERS = "Phive/ControllerSetParam/InterestSpotActor.phive__ControllerSetParam.bgyml"
EMITTER_DIR = "Component/PerceptionEmitterParam/"
EMITTER_SUFFIX = ".game__component__PerceptionEmitterParam.bgyml"
EMITTER_DROP = ("AdvancedEmitters",)
QUIET = "Quiet"
GUARD_AFFILIATION = "Component/AffiliationParam/NpcSecurityGuard.game__component__AffiliationParam.bgyml"

# The puppet is no use without these: no AS, no model, nowhere to put a sword.
REQUIRED_COMPONENTS = ("ASRef", "ModelInfoRef", "EquipmentUserRef")
# Blackboard keys of the EquipmentUser: the instance parameters a create request can set.
EQUIP_KEY_PREFIX = "EquipmentUser_"

# Components set to the engine's shared defaults, the ones the simple event actors use.
# These files are not in any actor pack; the engine holds them.
FIXED_COMPONENTS = {
    "ActorLogicNodeRef": "Work/Logic/NodeDefinition/Node/ActorLogicSimpleActor.aidefn",
    "PreActorSettingRef": "?ActorSystem/PreActorSetting/ActorOnly.game__actor__PreActorSetting.bgyml",
    "SystemSetting": "?ActorSystem/ActorSystemSetting/GameActorDefault.engine__actor__ActorSystemSetting.bgyml",
    "WorldInfoRef": "?Component/WorldInfoParam/Default.game__component__WorldInfoParam.bgyml",
    "XLinkRef": "?Component/XLink/ActorBasic.engine__component__XLinkParam.bgyml",
}

# ActorInfo fields of the player row that belong to the player only. SLinkUserName names the
# sound user and is kept unless the pack is built without sound.
DROP_INFO_FIELDS = ("ActorName",)
SOUND_INFO_FIELDS = ("SLinkUserName",)
# Always calculated while loaded: the puppet is wherever its player is.
INFO_OVERRIDES = {"CalcRadius": 100000.0, "CoreUsedLevel": byml.UInt(0)}
# The puppet's ActorParam is the player's merged with its $parent, Player_Base, in one file. The
# game parses an ActorParam in a heap of its size-table entry, and the player's entry is sized for
# its own file only: Player_Adult's ActorParam is a 776-byte stub (entry 6,232) and Player_Base's
# has its own entry (13,336). With the player's entry alone the adult puppet's 1,508-byte file ran
# out of heap: the 0x98-byte engine__actor__ActorParam object (factory main+0x9a9300) got a null
# pointer and every create was dropped (issue 111). The puppet's entry is the sum of the entries of
# every file in the $parent chain that flatten_actor_param merges (actor_param_chain).

# Room left in a size-table entry above the bytes we wrote.
PACK_SIZE_MARGIN = 0x1000

# Stand-ins for other players' projectiles (issue 85). The copy of a slingshot seed, an arrow or a
# hookshot tip used to be the game's own shootable, made without a shooter: it starts in its
# `UsedExternally` state, and the seed's ShootableParam hides it until it is shot
# (`IsPrepareVisibleOff`), so in the player logs every seed copy was made and none was seen.
# A stand-in is the shootable's model only, with the shared default components the puppet uses:
# no physics, sensor, attack, AI, effects or sound. It is drawn wherever the hook puts it and can
# hit nothing (the hook's CoopSpawn::StandIn has the same names; CoopShot_Bomb and CoopShot_Bombchu are in HeldStandIn). A romfs without the source pack
# (the tests' made-up one) gets no stand-in.
STAND_INS = (
    ("Shootable_DekuSeed", "CoopShot_Seed"),
    ("NormalArrow", "CoopShot_Arrow"),
    ("Shootable_Hook", "CoopShot_Hook"),
    ("Shootable_HookLong", "CoopShot_HookLong"),
    # Issue 151: another player's cast lure, seen but never bitten by a fish here.
    ("Weapon_Lure", "CoopShot_Lure"),
    ("Weapon_SinkingLure", "CoopShot_SinkingLure"),
    # Issue 169: another player's bomb while it is in their hands. The game's own bomb copy kept
    # its physics body's fall between the hook's places and dropped out of the puppet's hands; the
    # stand-in has no body. It keeps the bomb's animations, so its fuse can blink.
    ("Item_Bomb", "CoopShot_Bomb"),
    # fix-owner5c-u6 (owner5c: "bombchu is invisible in puppets hands"): the bombchu the same way. The game's own
    # Item_Bombchu fell through the hands (no Lifter holds a copy one), so fix-owner5b-u4 made none while held; the
    # stand-in (no body) is drawn there. It keeps the bombchu's animations (LiftableExplodeObject_Bombchu).
    ("Item_Bombchu", "CoopShot_Bombchu"),
    # Issue 85: another player's thrown boomerang. The game's own one made here homed on this
    # game's enemies and hit them.
    ("Weapon_Boomerang", "CoopShot_Boomerang"),
    # Issue 199: another player's Epona under their puppet while they ride. The game's own horse
    # made here would run on her own AI; the stand-in is her model and animations only, placed
    # and played by the hook (lichii/hook/coop_ride.h).
    ("Animal_Epona_Adult", "CoopRide_Epona"),
    # Issue 166: the seed and the arrow once more, as stand-ins that also keep the shootable's own
    # effect and sound users (STAND_IN_XLINK). The hook asks for these first and plays the
    # shootable's hit effect on the copy with the game's own xlink search and emit, where the copy
    # lands; no AI and no extra actor. A game that will not make one gets the plain stand-in above.
    ("Shootable_DekuSeed", "CoopShotFx_Seed"),
    ("NormalArrow", "CoopShotFx_Arrow"),
    # Issue 198 (row 8): the seed once more, as CoopShotFx_Seed plus the seed's Tail trail (an AI root,
    # STAND_IN_EFFECTS). The hook asks for it before CoopShotFx_Seed; a game that drops it 3 times in a
    # row gets CoopShotFx_Seed (the copy without a trail) for the session.
    ("Shootable_DekuSeed", "CoopShotTrail_Seed"),
)
STAND_IN_COMPONENTS = ("ModelInfoRef", "LODRef")
# Issue 166: these keep the shootable's ELink, SLink and XLink params (in place of the shared
# ActorBasic XLink param) and its ELinkUserName / SLinkUserName in the ActorInfo row, as the puppet
# keeps the player's for its sounds. Still no physics, sensor, attack or AI: nothing plays by
# itself; the hook's CoopSpawn::EffectStandIn has the same names.
# design-trial-weapon-looks-0144 P5: the hookshot / longshot tip and the boomerang stand-ins too, so a copy can wear
# its thrower's Trial weapon look (the pack's Coop_Look_* keys on Shootable_Hook / Item_Boomerang); they keep the
# shootable's own sound user (no landing sound is played on them).
STAND_IN_XLINK = ("CoopShotFx_Seed", "CoopShotFx_Arrow", "CoopShotTrail_Seed", "CoopShot_Hook", "CoopShot_HookLong",
                  "CoopShot_Boomerang")
STAND_IN_XLINK_COMPONENTS = ("ELinkRef", "SLinkRef", "XLinkRef")
# Issue 166: their sound user is the shared `ReactionHit` (not the shootable's, which has only
# `Shoot` for the seed): its `Hit_SlingShot_Bullet` / `Hit_Bow_Arrow` are the sounds the shootable's
# own hit code plays where it lands. The hook plays that key on the copy with the game's own SLink
# emit (CoopProjectiles::HitSound). The copy never shoots, so the `Shoot` key is not missed.
STAND_IN_SLINK_USER = {"CoopShotFx_Seed": "ReactionHit", "CoopShotFx_Arrow": "ReactionHit",
                       "CoopShotTrail_Seed": "ReactionHit"}
# Components some stand-ins keep beyond the model (by stand-in name): the animation set, so the
# hook can play the owner's animation on it (the bomb's Bomb_Blink; the hookshot tip's chain, whose
# length is its animation set's ChainExtend, issue 85).
STAND_IN_EXTRA_COMPONENTS = {
    "CoopShot_Bomb": ("ASRef", "ASInfoRef", "AnimationRef"),
    "CoopShot_Bombchu": ("ASRef", "ASInfoRef", "AnimationRef"),
    "CoopShot_Hook": ("ASRef", "ASInfoRef", "AnimationRef") + STAND_IN_XLINK_COMPONENTS,
    "CoopShot_HookLong": ("ASRef", "ASInfoRef", "AnimationRef") + STAND_IN_XLINK_COMPONENTS,
    "CoopShot_Boomerang": STAND_IN_XLINK_COMPONENTS,
    "CoopRide_Epona": ("ASRef", "ASInfoRef", "AnimationRef"),
    "CoopShotFx_Seed": STAND_IN_XLINK_COMPONENTS,
    "CoopShotFx_Arrow": STAND_IN_XLINK_COMPONENTS,
    "CoopShotTrail_Seed": STAND_IN_XLINK_COMPONENTS,
}
# P3 (design-anim-sync-all, horse hit): another player's Epona, CoopRide_Epona, is also hit like their own one.
# Without a sensor or Life our Link's blade passed through her and the owner's Epona was never told. She gets her
# own hit pieces from Animal_Epona_Adult's pack (2026-12-08): a body that is her target sensor chain only (the
# ControllerSet's TgtContact collection on AnimalReceipt, the Tgt controller sensor tracking Spine_1, the TgtBody
# sensor on the Animal layer, its shape Tgt_TgtBody and the Tgt alias), as the game's sensor-only actors have it
# (AtHitPerceiveAreaActor, AirWall_EnemyPerceptionSight: no character controller, entity or matter body), so she
# never falls, pushes or stands in anyone's way; her SensorHitRef (Horse) as it is; and a LifeRef of her own cut as
# the _Pvp copies' (pvp_life: calculator extensions None, so no Horse-only helper reads a horse part the copy does not
# have; no save sync). The hook holds that Life up and sends the hit to the owner (lichii/hook/coop_horse_hit.h).
RIDE_HIT = ("CoopRide_Epona",)
RIDE_HIT_SENSORS = {"CColSensorNamePathAry": ("TgtContact",), "ControllerSensorNamePathAry": ("Tgt",),
                    "RigidBodySensorNamePathAry": ("TgtBody",), "AliasSensorList": ("Tgt",)}
RIDE_HIT_KEEP = ("InitializerName",)
# ActorInfo fields of the shootable that a model-only actor must not take over.
STAND_IN_DROP_INFO = ("ActorName", "ELinkUserName", "SLinkUserName")
# Issue 198: stand-ins that also play one effect of the shootable's ELink user, through an AI root
# like the impact actors' (below), once when the copy is made. A seed copy is a few pixels for the
# ~0.1 s it flies; the shooter's own seed draws its `Tail` (a trail; key from the seed's ELink user
# table, shot-impacts). The copy is made as the seed is nocked, so the trail runs from then on and
# draws where the copy moves. Only these stand-ins get it (CoopShot_Seed and CoopShotFx_Seed stay as
# they were: the fallbacks). Every one is left out of a pack built without stand_in_effects.
# (stand-in name: (ELink user, xlink key))
STAND_IN_EFFECTS = {
    "CoopShotTrail_Seed": ("Shootable_DekuSeed", "Tail"),
}


# Issue 166: the spark and sound where another player's seed or arrow lands. In the shooter's game
# the shootable's own code plays them; a copy (a stand-in) runs none of it. An impact actor is made
# where the copy lands: no model, an ELink and/or SLink user, and an AI root that plays one xlink key
# once (ainb.oneshot_root, from the Business Scrub seed's AI). Users and keys read from the
# romfs's ELink2/SLink2 files (2026-11-11): the seed's ELink user has `Hit_AdditionalAttacker`
# (its SLink user only `Shoot`); the surface sounds are the shared SLink user `ReactionHit`'s
# `Hit_SlingShot_Bullet` and `Hit_Bow_Arrow` (each with lava, sand, water, bog variants by
# material); the arrow's ELink and SLink users both have `Hit_AdditionalAttacker`.
# (name, ELink user, SLink user, xlink key)
IMPACTS = (
    ("CoopHit_SeedSpark", "Shootable_DekuSeed", None, "Hit_AdditionalAttacker"),
    ("CoopHit_SeedSound", None, "ReactionHit", "Hit_SlingShot_Bullet"),
    ("CoopHit_Arrow", "NormalArrow", "NormalArrow", "Hit_AdditionalAttacker"),
    ("CoopHit_ArrowSound", None, "ReactionHit", "Hit_Bow_Arrow"),
)
# Where the AI template comes from, and the row the impacts' rows start from (AI, ELink and SLink).
# Row 343: another player's Din's Fire dome. The cast makes its own actor, `ExpandFireField` (romfs pack: AI that
# grows its attack sphere and follows its maker, physics, `SensorHitRef`, `ChemicalRef` fire, `ShootableRef`); the
# dome is that actor's ELink user `ExpandFireField`'s key `DinFire` (ELink2 table, docs/puppet.md "Link effects").
# The game's own one made here would burn and hit this game's enemies a second time, so the copy is a stand-in with
# the field's ELink param and its LOD only (no model: the field has none), the shared defaults, and the field's
# ActorInfo row less its model and name fields (as the impacts'). No AI: the hook plays `DinFire` on it with the
# game's own search and emit, once (CoopSpawn::CastFieldStandIn, Copy::effect). (stand-in name, source actor)
FIELD_STAND_INS = (("CoopFx_DinFire", "ExpandFireField"),)
FIELD_COMPONENTS = ("ELinkRef", "LODRef")
IMPACT_SOURCE = "Shootable_ScrubBusinessSees"
IMPACT_TEMPLATE = "AI/Shootable_ScrubBusinessSees_PostUpdateMatrix.root.ainb"
ELINK_DIR = "Component/ELink/"
ELINK_SUFFIX = ".engine__component__ELinkParam.bgyml"
# Row fields of the source that are about its model or name: an impact has neither.
IMPACT_DROP_INFO = ("ActorName", "AnimationResources", "DisplayRadius", "FmdbName", "LoadRadius",
                    "ModelAabbMax", "ModelAabbMin", "ModelProjectName", "UsePreActorRenderer",
                    "ELinkUserName", "SLinkUserName")
IMPACT_COMPONENTS = {
    "LODRef": "?Component/LODParam/Default.engine__component__LODParam.bgyml",
}


class StageClock:
    """Phase 0 of design-pack-parts-0144: one "stage <name> <seconds>" line per stage of the make, into the log (the
    kit's make.out). start(name) ends the stage running (its line) and starts the next; end() ends the last. Times
    only: nothing the make writes changes."""

    def __init__(self, log=print, clock=time.monotonic):
        self.log = log
        self.clock = clock
        self.name = None
        self.t0 = 0.0

    def start(self, name):
        self.end()
        self.name = name
        self.t0 = self.clock()

    def end(self):
        if self.name is not None:
            self.log(f"stage {self.name} {self.clock() - self.t0:.1f}")
            self.name = None


class BuildError(RuntimeError):
    pass


def puppet_name(variant):
    return f"CoopPuppet_{variant}"


def quiet_name(actor):
    """The puppet's copy no perception sees: CoopPuppet_Child -> CoopPuppet_ChildQuiet, and
    CoopPuppet_Child_Red -> CoopPuppet_ChildQuiet_Red (still a tunic actor to the hook)."""
    for v in VARIANTS:
        plain = puppet_name(v)
        if actor == plain or actor.startswith(plain + "_"):
            return plain + QUIET + actor[len(plain):]
    raise BuildError(f"{actor} is no puppet")


# --- Character Select (github.com/snaildev99/OoT-Character-Select): a puppet per character ---------------
# That mod lets a player be one of over a hundred characters; each is a player model under a file name
# of its own, Model/Player_<variant>_C<file>.Player_<variant>.bfres (file = the stored character number
# less 2). A puppet that shows such a player is the plain puppet with that model project, exactly as a
# tunic colour's puppet is: nothing of the mod's is copied, the game loads the mod's own file. Its
# characters.json (beside its romfs folder) lists the files it has and the heap sizes its models need.
CHARACTERS_FILE = "characters.json"
CHARACTERS_MOD = "OoT Character Select"
CHARACTERS_FORMAT = 1
CHARACTER_HEAPS = ("InstanceHeapSize", "PreActorRenderInfoHeapSize")


def character_actor(variant, file):
    """Still a tunic actor to the hook (CoopPuppet_<variant>_<something>), so its checks apply."""
    return f"CoopPuppet_{variant}_C{file:03d}"


def character_project(variant, file):
    return f"Player_{variant}_C{file:03d}"


# Row R1 (g4-charsel-native): that mod's hook formats "Model/%s.%s.bfres" with the VIEWER's pick whenever the project
# is exactly Player_Child / Player_Adult (snail-cs-src mods/build.py character_models, part 3), whatever actor asks.
# So in a game with the mod, every Link that names the player's project (a remote player's real Player CoopNative_<Age>,
# a plain Link puppet and its quiet/_Pvp/twin copies) showed the viewer's own character, with Link's unretargeted clips.
# With the mod found, those actors name the game's Link model under a project of their own, which the hook never matches.
def link_project(variant):
    return f"CoopLink_{variant}"


def write_link_projects(romfs, out_romfs, dicts, table, log=print):
    """{variant: project}: the game's `Model/Player_<v>.Player_<v>.bfres` copied byte for byte as
    `Model/CoopLink_<v>.Player_<v>.bfres` (the same textures by name), sized as the game's entry."""
    out = {}
    for v in VARIANTS:
        rel = f"Model/Player_{v}.Player_{v}.bfres.zs"
        src = os.path.join(romfs, *rel.split("/"))
        if not os.path.isfile(src):
            log(f"characters: no {rel} in this romfs: Player_{v}'s Links keep the player's project")
            continue
        data = read(src)
        dst = f"Model/{link_project(v)}.Player_{v}.bfres.zs"
        write(os.path.join(out_romfs, *dst.split("/")), data)
        table.add_new(strip_zs(dst), table.get(strip_zs(rel)) or len(dicts.decompress(data)) + PACK_SIZE_MARGIN)
        out[v] = link_project(v)
        log(f"characters: the Links of other players ({v}) name {dst} (the Character Select hook redirects "
            f"Player_{v} to your own pick)")
    return out


def charsel_native_wanted(mod_dir):
    """Whether the pack makes co-op's own Characters tab (charsel_ui.py): not when the Character Select mod is in the
    mods (character_select_mods: its characters.json, where find_characters looks, switched on; with its NPC models or
    only its default part) with a code patch of its own (exefs/*.ips or *.pchtxt): his files and his code are then the
    tab's. The kit decides the same for the code patch it puts in before the game's build (kit-paths.ps1
    Test-KitCharselNative), so the game and the pack agree."""
    for root, name, _doc in character_select_mods(mod_dir):
        try:
            code = os.listdir(os.path.join(root, name, "exefs"))
        except OSError:
            code = []
        if any(n.lower().endswith((".ips", ".pchtxt")) for n in code):
            return False
    return True


# The Character Select mod retargets the player's animation sets: its own Pack/Actor/Player_<age>.pack has the
# player's AnimationParam with IsRetarget on every set, because a character's leg bones carry the character's own
# lengths and the game keeps them only when the clips are retargeted (the mod's README, "The ankles"). A character's
# puppet is built from the player's pack, so it takes the mod's AnimationParam too: built from the game's, it played
# Link's clips with Link's leg lengths on the character's legs, which the player's own character does not.
ANIMATION_PARAM_DIR = "Component/AnimationParam/"


def character_animation_params(members, mod_members):
    """{member path: bytes} of each AnimationParam of `members` (the game's Player_<age> pack) that the mod's own copy
    of that pack (`mod_members`) changed. Nothing else of the mod's pack is taken."""
    return {p: mod_members[p] for p in members
            if p.startswith(ANIMATION_PARAM_DIR) and p in mod_members and mod_members[p] != members[p]}


# A character with clips of its own (the cow, 2026-11-23): the mod's AnimationParam names the sets 04 and 01
# Player_<age>_<set>C_Animation, and the mod's code turns that name into the file of the character the player picked
# (Model/Player_<age>_<set>_Animation_C<nnn>.anim.bfres, its own clips where it has them) or into the game's set. That
# code goes by the player's own pick, not by the actor, so a character's puppet names its character's file itself.
OWN_SET_NAME = re.compile(r"Player_(Adult|Child)_(\d\d)C_Animation")


def own_set_file(age, anim_set, file):
    return f"Model/Player_{age}_{anim_set}_Animation_C{file:03d}.anim.bfres.zs"


def character_own_sets(params, file, has_file):
    """{path: bytes} of the AnimationParams `params` (character_animation_params) for the character `file`: each set
    named OWN_SET_NAME becomes Player_<age>_<set>_Animation_C<file> when has_file(own_set_file(...)), else the game's
    Player_<age>_<set>_Animation. A param without such a set is returned as it is."""
    out = {}
    for path, data in params.items():
        doc = byml.loads(data)
        renamed = False
        for r in doc.get("AnimationResources", []) if isinstance(doc, dict) else []:
            m = OWN_SET_NAME.fullmatch(str(r.get("ModelProjectName", "")))
            if m:
                age, anim_set = m.groups()
                own = has_file(own_set_file(age, anim_set, file))
                r["ModelProjectName"] = (f"Player_{age}_{anim_set}_Animation_C{file:03d}" if own
                                         else f"Player_{age}_{anim_set}_Animation")
                renamed = True
        out[path] = byml.dumps(doc, struct.unpack_from("<H", data, 2)[0]) if renamed else data
    return out


def character_param_entry(game_entry, old, new):
    """The size-table entry of a packed file the mod made longer: the game parses it in a heap of the entry, so the
    entry grows by the growth, 32-byte aligned (the mod's own rule: 80 bytes short, the loading thread died)."""
    return game_entry + ((max(0, len(new) - len(old)) + 0x1F) & ~0x1F)


def profile_mod_off(mods_root, name):
    """Longshot 4 (design-longshot4-install I6): the pack is a profile's manual mod (<profile>/mods/coop-puppet) and the
    profile's profile.json "mods" list switches the others (v4 profiles.md "mods") by Longshot's rule
    (merge_tables.profile_switch): only the first entry with the folder's exact id (its mod.toml id, else local/<name>)
    switches it; no such entry: a mod.toml folder is off, a plain one off once the list is recorded. No profile.json:
    on (not a v4 profile). kit-paths.ps1 Test-KitModListOff says the same for the kit."""
    profile = os.path.dirname(os.path.abspath(mods_root))
    if not os.path.isfile(os.path.join(profile, "profile.json")):
        return False
    entries, recorded = merge_tables.read_profile(profile)
    return not merge_tables.profile_switch(entries, recorded, mods_root, name)


def mod_list_off(mods_root, name):
    """The Mods tab's list (mods/coop-mods.list, "coop-mods 1") names `name` (its path under mods with '/') off: the
    first row for it, letters without case (as Longshot reads it). No list or no row: on (C #58: a mod switched off
    loads no models, so its characters get no puppets), unless the list has the "default off" line (Original game,
    hos_coop_mods.h): then a mod with no row is off too."""
    fold = lambda t: "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in t.replace("\\", "/"))
    try:
        with open(os.path.join(mods_root, "coop-mods.list"), "rb") as f:
            lines = f.read().decode("utf-8", "replace").split("\n")
    except OSError:
        return False
    if lines[0].rstrip("\r") != "coop-mods 1":
        return False
    default_off = False
    for line in lines[1:]:
        line = line.rstrip("\r")
        default_off = default_off or line == "default off"
        for state in ("on ", "off "):
            if line.startswith(state) and fold(line[len(state):]) == fold(name):
                return state == "off "
    return default_off


def mod_roots(mod_dir):
    """The mods folders the pack at `mod_dir` is made beside: its parent (an emulator's load/<title id>, or Longshot 4's
    <profile>/mods), and the mods folder of a `contents/<title id>/<pack>` layout."""
    here = os.path.abspath(mod_dir)
    roots = [os.path.dirname(here)]
    if os.path.basename(os.path.dirname(os.path.dirname(here))).lower() == "contents":
        roots.append(os.path.dirname(os.path.dirname(os.path.dirname(here))))
    return roots


def mod_switched_off(roots, root, name):
    """Whether the mod folder `name` in `root` (one of mod_roots) is switched off: the Mods tab's list in the
    `contents/<title id>/<pack>` layout (mod_list_off), the profile's profile.json for Longshot 4's <profile>/mods
    (profile_mod_off). The one off test of the pack tool, so find_characters and charsel_native_wanted cannot drift
    (row 530 round 2: charsel_native_wanted asked only the Mods tab)."""
    if len(roots) > 1:
        return mod_list_off(roots[1], f"contents/{os.path.basename(root)}/{name}" if root == roots[0] else name)
    return os.path.basename(root).lower() == "mods" and profile_mod_off(root, name)


def character_select_folders(root, contents=True):
    """The folders under `root` (names with '/') a Character Select characters.json is looked for in: each folder in
    root, then each mod folder deeper down as the game and the merge tool find them (merge_tables.find_mods: romfs or
    exefs in it, up to MAX_DEPTH deep, none of its folders starting with '-', '_' or '.'). Row 2095: his release zip
    extracted into mods puts the mod at <zip folder>/mods/OoT Character Select; the game loaded it and the merge saw
    it, the pack did not and kept co-op's own Characters tab beside his (both add his saved values). contents=False:
    leave out the contents/<title id> folders (the mods root of the contents layout: the pack's own title folder is a
    root of its own, mod_roots)."""
    try:
        names = sorted(n for n in os.listdir(root) if os.path.isdir(os.path.join(root, n)))
    except OSError:
        return []
    deeper = sorted(n for n in merge_tables.find_mods(root)
                    if "/" in n and (contents or merge_tables.fold(n.split("/", 1)[0]) != "contents"))
    return names + deeper


def character_select_mods(mod_dir, log=None):
    """(root, folder name, characters.json) of each Character Select mod (a characters.json of CHARACTERS_FORMAT for
    CHARACTERS_MOD, its folder not starting with '-', '_' or '.') in mod_roots(mod_dir) (character_select_folders: nested
    mod folders too, each folder once) that is switched on
    (mod_switched_off), in order. `log`, when given, hears of the ones switched off and of a characters.json that
    cannot be read."""
    roots = mod_roots(mod_dir)
    seen = set()
    for root in roots:
        for name in character_select_folders(root, contents=root == roots[0]):
            here = os.path.normcase(os.path.abspath(os.path.join(root, name)))
            if here in seen:
                continue
            seen.add(here)
            path = os.path.join(root, name, CHARACTERS_FILE)
            if name.startswith(("-", "_", ".")) or not os.path.isfile(path):
                continue
            try:
                with open(path, encoding="utf-8") as f:
                    doc = json.load(f)
            except (OSError, ValueError) as e:
                if log:
                    log(f"characters: {path} could not be read ({e}): no character puppets")
                continue
            if not isinstance(doc, dict) or doc.get("mod") != CHARACTERS_MOD or doc.get("format") != CHARACTERS_FORMAT:
                continue
            if mod_switched_off(roots, root, name):
                if log:
                    log(f"characters: {name} is switched off in the Mods tab: no character puppets from it")
                continue
            yield root, name, doc


def find_characters(mod_dir, log=print):
    """The Character Select mod among the mods the pack is made into: {"mod": its folder, "files":
    {file number: [variants it has a model for]}, "heaps": {variant: {field: bytes}}, "numbers": {file:
    stored number}, "colours": {"offset", "head"} or None}, or None. Looked for beside the pack (an emulator's load/<title id>) and in the mods
    folder of a `contents/<title id>/<pack>` layout. A list that cannot be read is said and left out."""
    for root, name, doc in character_select_mods(mod_dir, log):
        path = os.path.join(root, name, CHARACTERS_FILE)
        try:
            files, numbers, names = {}, {}, {}
            for row in doc["characters"]:
                if row.get("picker") and "number" in row and "name" in row:
                    names[int(row["number"])] = str(row["name"])
                if "file" not in row:
                    continue
                n = int(row["file"])
                have = [v for v in VARIANTS if os.path.isfile(os.path.join(
                    root, name, "romfs", "Model", f"{character_project(v, n)}.Player_{v}.bfres.zs"))]
                if have:
                    files[n], numbers[n] = have, int(row["number"])
            heaps = {v: {k: int(doc["actor_heaps"][v][k]) for k in CHARACTER_HEAPS} for v in VARIANTS}
            # The mod's colour routine for a puppet (optional): main's offset and its first 16 bytes, which
            # the hook checks before it calls it (docs/puppet.md).
            colours = None
            if isinstance(doc.get("puppet_colours"), dict):
                c = doc["puppet_colours"]
                offset, head = int(c["offset"]), str(c["head"]).lower()
                if not 0 < offset < 1 << 32 or len(head) != 32 or any(ch not in "0123456789abcdef" for ch in head):
                    raise ValueError("puppet_colours: offset and 32 hex digits of head wanted")
                colours = {"offset": offset, "head": head}
        except (OSError, ValueError, KeyError, TypeError) as e:
            log(f"characters: {path} could not be read ({e}): no character puppets")
            continue
        if files:
            return {"mod": name, "dir": os.path.join(root, name), "files": files, "heaps": heaps,
                    "numbers": numbers, "names": names, "colours": colours}
    return None


# The pack's RSDB tables and size table are the game's plus the pack's rows, and they replace the mod's own copies
# (the game reads one file per path). So the Character Select mod's own changes to them go into the pack's: its rows
# that differ from the game's (its Player rows' larger heaps: up to 685 bones), its size-table entries (its model
# files, its larger files). Read from the mod's own files, nothing about their contents assumed; a mod without a copy
# of a table changes nothing.
def character_mod_rows(characters, table_rel, dicts, game_rows, log=print):
    """The rows of the mod's own copy of an RSDB table (`table_rel`, the game's path) that are new or differ from the
    game's `game_rows` ({id: row}), in the mod's order."""
    path = os.path.join(characters["dir"], "romfs", table_rel)
    if not os.path.isfile(path):
        return []
    try:
        rows = byml.loads(dicts.decompress(read(path)))
    except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
        log(f"characters: {characters['mod']}'s {table_rel} could not be read ({e}): its rows left out")
        return []
    return [r for r in rows if isinstance(r, dict) and "__RowId" in r and game_rows.get(r["__RowId"]) != r]


def character_player_rows(characters, rows):
    """The Player_<age> rows (`rows`: {id: row}, the mod's if it changed them) with at least the heaps the mod's
    characters.json asks for (actor_heaps): the player's own Link is one of the characters, as with the mod alone."""
    out = []
    for v in VARIANTS:
        row = rows.get(f"Player_{v}")
        if row is None:
            continue
        row = dict(row)
        for key, size in characters["heaps"][v].items():
            old = row.get(key)
            size = max(int(size), int(_num(old or 0)))
            row[key] = type(old)(size) if isinstance(old, byml._Num) else size
        out.append(row)
    return out


def merge_character_table(table, characters, rs_rel, dicts, log=print):
    """The mod's own size table into ours (the larger size of each entry: a file either side makes), when it is for
    the game's version; then each character model file with no entry gets one, sized as its unpacked file plus the
    margin (as a skin's file). The count of entries changed."""
    tables = sorted("System/Resource/" + os.path.basename(t) for t in glob.glob(os.path.join(
        characters["dir"], "romfs", "System", "Resource", "ResourceSizeTable.Product.*.rsizetable.zs")))
    name = skin.pick_table(tables, rs_rel)
    changed = 0
    if name == rs_rel:
        try:
            theirs = rstb.Rstb.loads(dicts.decompress(read(os.path.join(characters["dir"], "romfs", name))))
        except (OSError, ValueError, rstb.RstbError) as e:
            log(f"characters: {characters['mod']}'s {name} could not be read ({e}): its entries left out")
            theirs = None
        for ours, mine in ((table.by_crc, theirs.by_crc if theirs else {}),
                           (table.by_name, theirs.by_name if theirs else {})):
            for k, size in mine.items():
                if ours.get(k, -1) < size:
                    ours[k] = size
                    changed += 1
    elif name is not None:
        log(f"characters: {characters['mod']}'s size table is for another game version ({name}): only its model "
            "files are sized")
    for n in sorted(characters["files"]):
        for v in characters["files"][n]:
            path = f"Model/{character_project(v, n)}.Player_{v}.bfres"
            if table.get(path) is not None:
                continue
            try:
                size = len(dicts.decompress(read(os.path.join(characters["dir"], "romfs", path + ".zs"))))
            except (OSError, ValueError) as e:
                log(f"characters: {path} could not be read ({e}): no size-table entry for it")
                continue
            table.add_new(path, ((size + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            changed += 1
    return changed


# Character Select's voices (docs/puppet.md, "Character voices"). An actor's ActorInfo row names in SLinkUserName the
# sound list it asks for in Sound/ResourceListPack/BarslistPack. The mod adds a list Player_<Age>_V<NN> per voice (NN:
# the stored character number in two upper-case hex digits), and its hook turns every request for Player_Child or
# Player_Adult into the list of the VIEWER's own pick. A puppet with the player's row would speak with the viewer's
# voice. So, when the mod has voice lists, each puppet names its own list: a character with a voice its
# Player_<Age>_V<NN>, every other puppet CoopPuppet_<Age> (a copy of the game's Player_<Age> list under a name the hook
# leaves alone). The pack's BarslistPack replaces the mod's (one file per path, as the RSDB tables): it is the mod's
# with the two copies added, made at pack time from the player's own files.
BARSLIST_GLOB = "Sound/ResourceListPack/BarslistPack.Product.*.byml.zs"
BARSLIST_TABLE = "BarslistTable"


def voice_list(variant, number):
    return f"Player_{variant}_V{number:02X}"


def puppet_sound_list(variant):
    return f"CoopPuppet_{variant}"


VOICE_LEVEL = 16   # the zstd level of the written voice archives (recompress's own default)


def voice_compress_tag(dicts, like):
    """What the written .bars.zs bytes depend on besides the archive: the dictionary recompress picks for them (the
    one the game's Player_Child.bars.zs was made with) and the level. Part of the voice cache's key (row 490,
    review-0140-m note 1)."""
    did = zs.frame_dict_id(like) if like else 0
    name = next((n for n, d in dicts.by_name.items() if d.dict_id() == did), None) if did else None
    return f"{name or '-'}:{VOICE_LEVEL}"


def character_voices(characters, romfs, dicts, log=print, game=None, voice_cache_dir=None):
    """The mod's BarslistPack for the game's version: {"rel": its path, "sha256": of the mod's file, "doc": the mod's
    lists with CoopPuppet_<Age> added, "lists": the names in it} when it has a voice list, else the first two only
    (the manifest records them, so the kit sees the file change). None when the mod has none or it cannot be read.
    `game`: the game's files as a hud reader (default: the folder `romfs`); a kit's pack is made from the player's
    .nup, which a .nup build extracts no sound file of: these were read from that folder, so a kit never had the
    characters' voices (nup-parity-0140).
    `voice_cache_dir`: the kit's voice cache (`--voice-cache`, voice_cache.py, row 490): a voice set kept there for
    exactly these characters, voice code and game files is put back instead of made (the answer's "cache_entry"),
    else the voices are made and the answer's "cache" says what to keep (build() stores it once they are written)."""
    game_files = game if game is not None else hud.DirReader(romfs)
    for r in sorted(game_files.glob(BARSLIST_GLOB)):
        mine = os.path.join(characters["dir"], "romfs", r)
        if not os.path.isfile(mine):
            continue
        # fix-puppet-voices-0144: the start merge writes the pack's lists into the mod's copy (merge_tables
        # merge_barslist) and keeps the mod's own in _coop-archives: the lists are made from the mod's own.
        mine = merge_tables.mod_original(characters["dir"], r)
        try:
            raw = read(mine)
            doc = byml.loads(dicts.decompress(raw))
            game = byml.loads(dicts.decompress(game_files.read(r)))
            lists, base = doc[BARSLIST_TABLE], game[BARSLIST_TABLE]
            if not isinstance(lists, dict) or not isinstance(base, dict):
                raise ValueError(f"no {BARSLIST_TABLE}")
        except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as e:
            log(f"characters: {characters['mod']}'s {r} could not be read ({e}): puppets keep the player's sound list")
            return None
        found = {"rel": r, "sha256": hashlib.sha256(raw).hexdigest()}
        voiced = sorted(k for k in lists if any(k.startswith(f"Player_{v}_V") for v in VARIANTS))
        if not voiced:
            log(f"characters: {characters['mod']}'s {r} has no voice lists: puppets keep the player's sound list")
            return found
        missing = [f"Player_{v}" for v in VARIANTS if f"Player_{v}" not in base]
        if missing:
            log(f"characters: the game's {r} has no {', '.join(missing)}: puppets keep the player's sound list")
            return found
        for v in VARIANTS:
            lists[puppet_sound_list(v)] = copy.deepcopy(base[f"Player_{v}"])
        log(f"characters: {len(voiced)} voice lists in {characters['mod']}'s {r}; puppets get their own sound lists")
        # Every pickable character's voice, made here from the player's own game (voices.py). The kit deletes the
        # mod's own voice files, so no list may still name one: a character whose voice is not made (no numpy, a
        # broken rule, a picker row the table does not know, a list for a number that is no picker row) gets the
        # silent archive, never Link's clips. Link's own models keep the game's Player_<Age> list (no V list).
        from . import voices
        names = characters.get("names") or {}
        made, why, no_numpy, entry, cache = None, None, False, None, None
        romfs_files = voices.RomfsFiles(romfs, dicts, game_files)
        if voice_cache_dir:
            # (the key's parts; an error here only turns the cache off for this make)
            try:
                like = romfs_files._read(f"{voices.RESOURCE}/Player_Child.bars.zs")
                cache = {"dir": voice_cache_dir, "names": names, "sources": voice_cache.sources_hash(),
                         "dict_sha": hashlib.sha256(read(os.path.join(romfs, "Pack", "ZsDic.pack.zs"))).hexdigest(),
                         "compress": voice_compress_tag(dicts, like)}
                entry, reason = voice_cache.lookup(cache["dir"], names, cache["sources"], cache["dict_sha"],
                                                   cache["compress"], romfs_files, log)
            except Exception as e:
                cache, reason = None, f"the kept files could not be read ({e})"
            if entry is None:
                log(f"voices: made now: {reason}")
        if entry is not None:
            made = {"lists": {v: {int(n): a for n, a in entry["lists"][v].items()} for v in VARIANTS},
                    "files": {}, "clips": []}
        else:
            recording = voice_cache.Recording(romfs_files) if cache else None
            # Row 526: each archive is kept as it is made, so a make stopped half way carries on at the next start.
            partial = voice_cache.Partial(cache["dir"], names, cache["sources"], cache["dict_sha"], cache["compress"],
                                          inputs=lambda: recording.inputs, log=log) if cache else None
            t0 = time.monotonic()
            try:
                made = voices.build(recording or romfs_files, names, log=log, resume=partial)
            except ImportError as e:   # no numpy: by design the pack is still made, characters silent (C2-1)
                why, no_numpy = str(e), True
                log(f"characters: no voices made ({e})")
            except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
                # row 489: every kit 0.12.0-0.13.1 lacked voice_table.json and this one quiet line hid it. The pack
                # is still made (silent archive below), but loudly, and coop_puppet.json says why (the pack hint).
                why = str(e)
                log(f"WARNING: characters: no voices made, Character Select's characters will be silent ({e})")
            if made:
                seconds = time.monotonic() - t0
                log(f"voices: made in {int(seconds // 60)} min {int(seconds % 60)} s")
                if cache:   # (never kept when no voice was made: a later numpy install makes real voices)
                    cache.update(inputs=recording.inputs, lists=made["lists"], made=set(made["files"]),
                                 seconds=seconds, partial=partial)
            cache = cache if made else None
        files = dict(made["files"]) if made else {}
        if made:
            for v in VARIANTS:
                for number, archive in made["lists"][v].items():
                    lists[voice_list(v, number)] = voices.list_entry(base[f"Player_{v}"], archive)
            log(f"characters: voices {'kept' if entry else 'made'} for {len(made['lists']['Child'])} characters "
                f"({len(entry['files']) if entry else len(made['files'])} files)")
        try:
            table = voices.load_table()
        except (OSError, ValueError) as e:
            table = {}
            log(f"characters: {os.path.basename(voices.TABLE)} could not be read ({e})")
        link = {n for n, name in names.items() if (table.get(name) or {}).get("link")}
        unvoiced = {}   # list name -> character number
        for v in VARIANTS:
            done = set(made["lists"][v]) if made else set()
            for k in [k for k in lists if k.startswith(f"Player_{v}_V")]:
                try:
                    number = int(k[len(f"Player_{v}_V"):], 16)
                except ValueError:
                    number = None
                if number in link:   # a Link model: the game's own Player_<Age> list, never the mod's deleted files
                    lists[k] = copy.deepcopy(base[f"Player_{v}"])
                elif number not in done:
                    unvoiced[k] = number
            for number in names:
                if number not in done and number not in link:
                    unvoiced[voice_list(v, number)] = number
        if unvoiced:
            who = sorted({names.get(n) or ("#%s" % n) for n in unvoiced.values()})
            reason = why or "the mod has a voice list for a number that is no picker row"
            try:
                quiet = voices.silent(voices.RomfsFiles(romfs, dicts, game_files), log=log)
            except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
                quiet = None
                for k in unvoiced:
                    del lists[k]
                log(f"characters: no voice for {', '.join(who)} ({reason}), and no silent archive ({e}): "
                    f"their lists are left out")
            if quiet:
                files.update(quiet["files"])
                for k in unvoiced:
                    v = "Child" if k.startswith("Player_Child_") else "Adult"
                    lists[k] = voices.list_entry(base[f"Player_{v}"], quiet["archives"][v])
                log(f"characters: no voice for {', '.join(who)} ({reason}): they are silent")
        return {**found, "doc": doc, "lists": set(lists), "made": made, "files": files, "why": why, "no_numpy": no_numpy,
                "cache_entry": entry, "cache": cache if not entry else None,
                "voice_cache": "off" if not voice_cache_dir else "hit" if entry else "failed"}
    return None


def puppet_sound_list_for(voices, variant, number):
    """The sound list a puppet's row names: its character's voice list when the mod has one, else CoopPuppet_<Age>."""
    if number is not None and voice_list(variant, number) in voices["lists"]:
        return voice_list(variant, number)
    return puppet_sound_list(variant)


def scene_npcs(romfs, dicts):
    """{scene: {Npc_ actor, ...}}: the Npc_ actors each scene (Banc/<area>/<scene>_Static/_Dynamic) places.
    guard_scenes opens their packs; nup_scene_npc_files extracts the same packs from a .nup."""
    placed = {}
    for path in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs"))):
        scene = os.path.basename(path)[: -len(".bcett.byml.zs")]
        for suffix in ("_Static", "_Dynamic"):
            if scene.endswith(suffix):
                scene = scene[: -len(suffix)]
        root = byml.loads(dicts.decompress(read(path)))
        for a in root.get("Actors", []) or []:
            name = a.get("Gyaml")
            if isinstance(name, str) and name.startswith("Npc_"):
                placed.setdefault(scene, set()).add(name)
    return placed


def scene_npc_pack(name):
    return f"Pack/Actor/{name}.pack.zs"


def guard_scenes(romfs, dicts):
    """{scene: [guard actor, ...]}: the scenes (Banc/<area>/<scene>_Static/_Dynamic) that place a stealth
    guard, an actor whose ActorParam takes GUARD_AFFILIATION. Only Npc_ actors are opened (every guard
    is one; the other placements are thousands of packs)."""
    placed = scene_npcs(romfs, dicts)
    guard = {}
    for name in sorted(set().union(*placed.values()) if placed else ()):
        src = os.path.join(romfs, *scene_npc_pack(name).split("/"))
        if not os.path.isfile(src):
            continue
        members = sarc.read(dicts.decompress(read(src)))
        try:
            guard[name] = ref_to_member(flatten_actor_param(members, name).get("AffiliationRef")) == GUARD_AFFILIATION
        except BuildError:
            guard[name] = False
    return {scene: sorted(n for n in names if guard.get(n)) for scene, names in sorted(placed.items())
            if any(guard.get(n) for n in names)}


def actor_param_path(actor):
    return f"Actor/{actor}.engine__actor__ActorParam.bgyml"


def ref_to_member(ref):
    """`?Component/X.bgyml` or `Work/Component/X.gyml` -> the member path inside a pack."""
    if not isinstance(ref, str):
        return None
    p = ref[1:] if ref.startswith("?") else ref
    if p.startswith("Work/"):
        p = p[5:]
        if p.endswith(".gyml"):
            p = p[:-5] + ".bgyml"
    return p


def _strings(v):
    if isinstance(v, dict):
        for x in v.values():
            yield from _strings(x)
    elif isinstance(v, list):
        for x in v:
            yield from _strings(x)
    elif isinstance(v, str):
        yield v


def actor_param_chain(members, actor):
    """The actor's ActorParam and its `$parent` chain: [(member path, document)], the actor first."""
    chain = []
    path = actor_param_path(actor)
    seen = set()
    while path:
        if path in seen:
            raise BuildError(f"$parent loop at {path}")
        seen.add(path)
        if path not in members:
            raise BuildError(f"{path} is not in the pack")
        doc = byml.loads(members[path])
        chain.append((path, doc))
        path = ref_to_member(doc.get("$parent")) if isinstance(doc, dict) else None
    return chain


def flatten_actor_param(members, actor):
    """The actor's ActorParam with its `$parent` chain merged in (child wins)."""
    chain = [doc for _, doc in actor_param_chain(members, actor)]
    comps = {}
    for doc in reversed(chain):
        comps.update(doc.get("Components", {}))
    return comps


def make_actor_param(player_components, sound=True, basic_xlink=False, effects=True):
    missing = [k for k in REQUIRED_COMPONENTS if k not in player_components]
    if missing:
        raise BuildError(f"the player's ActorParam has no {', '.join(missing)}")
    keep = KEEP_COMPONENTS + (SOUND_COMPONENTS if sound else ()) + (EFFECT_COMPONENTS if effects else ())
    comps = {k: player_components[k] for k in keep if k in player_components}
    comps.update(FIXED_COMPONENTS)
    if sound and not basic_xlink and player_components.get("XLinkRef"):
        comps["XLinkRef"] = player_components["XLinkRef"]
    return {"Components": comps}


def collect_members(members, root_doc):
    """Every pack member that root_doc refers to, directly or through other members."""
    out = {}
    todo = [s for s in _strings(root_doc)]
    while todo:
        p = ref_to_member(todo.pop())
        if p in out or p not in members:
            continue
        out[p] = members[p]
        if p.endswith(".bgyml"):
            try:
                todo.extend(_strings(byml.loads(members[p])))
            except byml.BymlError:
                pass
    return out


def blackboard_table(files, path):
    """A BlackboardParamTable with its $parent chain merged: {array name: {key: entry}}."""
    chain, seen = [], set()
    while path and path in files and path not in seen:
        seen.add(path)
        doc = byml.loads(files[path])
        chain.append(doc)
        path = ref_to_member(doc.get("$parent"))
    out = {}
    for doc in reversed(chain):
        for name, arr in doc.items():
            if isinstance(arr, list):
                for e in arr:
                    if isinstance(e, dict) and "BBKey" in e:
                        out.setdefault(name, {})[e["BBKey"]] = e
    return out


def equipment_keys(files, actor_param):
    """The EquipmentUser_* instance keys the puppet's EquipmentUser blackboard table has.

    Follows EquipmentUserRef and its $parent chain to the first BlackboardTableRef.
    Raises BuildError when there is none: the puppet could not wear anything.
    """
    path = ref_to_member(actor_param["Components"].get("EquipmentUserRef"))
    seen = set()
    table = None
    while path and path not in seen:
        seen.add(path)
        if path not in files:
            raise BuildError(f"{path} is not in the pack")
        doc = byml.loads(files[path])
        table = ref_to_member(doc.get("BlackboardTableRef"))
        if table:
            break
        path = ref_to_member(doc.get("$parent"))
    if not table or table not in files:
        raise BuildError("the EquipmentUserParam names no blackboard table in the pack")
    keys = []
    for arr in blackboard_table(files, table).values():
        keys += [k for k, e in arr.items() if k.startswith(EQUIP_KEY_PREFIX) and e.get("IsInstanceParam")]
    if not keys:
        raise BuildError(f"{table} has no {EQUIP_KEY_PREFIX}* instance keys")
    return sorted(keys)


def footstep_path(actor):
    return f"{FOOTSTEP_DIR}{actor}{FOOTSTEP_SUFFIX}"


def puppet_footstep(doc, actor):
    """The puppet's own footstep param, Dark Link's changes over the player's file (see
    FOOTSTEP_OVERRIDES): (member path, bytes, the player's member path it replaces), or None when
    the ActorParam has no footstep component."""
    src = ref_to_member(doc["Components"].get("SoundFootStepRef"))
    if not src:
        return None
    if not src.startswith(FOOTSTEP_DIR) or not src.endswith(FOOTSTEP_SUFFIX):
        raise BuildError(f"unexpected footstep param {src}")
    own = {"$parent": "Work/" + src[:-len(".bgyml")] + ".gyml"}
    own.update(FOOTSTEP_OVERRIDES)
    return footstep_path(actor), byml.dumps(own), src


def slink_path(actor):
    return f"{SLINK_DIR}{actor}{SLINK_SUFFIX}"


def footstep_entry(table, members, path, data, src):
    """The size-table entry of an own footstep param (a puppet's, a native copy's): the player's file it stands in
    for (the game's entries run about 5.3 KB over the file), plus any bytes it is longer."""
    return max((table.get(src) or 0) + max(0, len(data) - len(members[src])), len(data) + PACK_SIZE_MARGIN)


def puppet_slink(doc, actor, user):
    """The puppet's own SLink param naming `user`: (member path, bytes, the player's member path)."""
    src = ref_to_member(doc["Components"].get("SLinkRef"))
    if not src:
        raise BuildError("the player's ActorParam has no SLinkRef")
    return slink_path(actor), byml.dumps({"UserName": user}), src


def emitter_path(actor):
    return f"{EMITTER_DIR}{actor}{EMITTER_SUFFIX}"


def perception_members(source_members):
    """The body-less Physics files of PERCEPTION_SOURCE's pack ({member path: bytes}), or None when
    that pack lacks them (then the puppets get no perception)."""
    paths = (PERCEPTION_PHYSICS, PERCEPTION_CONTROLLERS)
    if not all(p in source_members for p in paths):
        return None
    physics = byml.loads(source_members[PERCEPTION_PHYSICS])
    if physics.get("ControllerSetPath") != "Work/" + PERCEPTION_CONTROLLERS[:-len(".bgyml")] + ".gyml":
        raise BuildError(f"{PERCEPTION_PHYSICS} names another controller set")
    if byml.loads(source_members[PERCEPTION_CONTROLLERS]):
        raise BuildError(f"{PERCEPTION_CONTROLLERS} is not empty: the puppet would get a body")
    return {p: source_members[p] for p in paths}


def puppet_emitter(members, src, actor):
    """The puppet's own emitter param: the player's `src` without EMITTER_DROP. (path, bytes, src)."""
    if src not in members:
        raise BuildError(f"the player's perception emitter {src} is not in the pack")
    own = {k: v for k, v in byml.loads(members[src]).items() if k not in EMITTER_DROP}
    if "$parent" in own:
        raise BuildError(f"the player's perception emitter {src} has a $parent")
    return emitter_path(actor), byml.dumps(own), src


def add_perception(doc, player_components, members, actor, files, perception):
    """Makes the puppet's ActorParam `doc` perceivable (PERCEPTION_SOURCE): the player's AffiliationRef,
    the puppet's own emitter param and the body-less physics. Returns the emitter's (path, bytes, the
    player's member path it stands in for)."""
    aff = player_components.get("AffiliationRef")
    src = ref_to_member(player_components.get("PerceptionEmitterRef"))
    if not aff or not src:
        raise BuildError("the player's ActorParam has no AffiliationRef or PerceptionEmitterRef")
    path, data, _ = puppet_emitter(members, src, actor)
    doc["Components"]["AffiliationRef"] = aff
    doc["Components"]["PerceptionEmitterRef"] = "?" + path
    doc["Components"]["PhysicsRef"] = "?" + PERCEPTION_PHYSICS
    files.update(collect_members(members, {"Components": {"AffiliationRef": aff}}))
    files.update(perception)
    files[path] = data
    return path, data, src


# Native puppets phase 1 (docs/native-puppets.md, `--puppet-body`, on in the kit): the puppet gets a body
# of its own, cut from the player's own ControllerSet ($parent chain merged): Link's shapes, matter bodies,
# contact collections and character controller, plus his cloth (hs-puppets-alt-b's `cloth` mode ran without
# the slot-10 crash). Left out: the sensors (Tgt/Atk/Chemical: nothing hits or is hit by the copy yet),
# ragdoll, rigid body entities (ride, elastic hands, reflect shield, liftable sweep), controller entities,
# IK and looking. Its character controller is the player's with DefaultMoveState Free, the value the game's
# placed NPCs use (Phive/CharacterControllerParam/Npc_Kokiri_MC_ThroughGround), so the body does not fall
# between the hook's places (the held bomb's fall, reports/held-bomb.md). Not run in a game yet.
BODY_KEYS = ("InitializerName", "ShapeNamePathAry", "MatterRigidBodyNamePathAry", "CColEntityNamePathAry")
CLOTH_KEYS = ("Cloth", "ClothAdvandecOption", "ClothList", "ClothReaction")
BODY_MOVE_STATE = "Free"
PHYSICS_DIR = "Component/Physics/"
PHYSICS_SUFFIX = ".engine__component__PhysicsParam.bgyml"
# The body's character controller runs the game's default component preset, as the placed NPCs' do
# (Npc_Kokiri_MC_ThroughGround names no PresetTypeName). The player's names the "Player" preset
# (Bootup pack, Phive/Config/PhiveConfig.byml, CharacterComponentPresetCollection), whose external
# components PlayerClimb, PlayerClimbLadder and PlayerRagdoll are built for the player's own body. The
# body has no ragdoll, so PlayerRagdoll's setup (vtable 0x84bbb9f8, CharacterExternalPlayerRagdoll, slot 5 at
# 0x80a19ac0) read the actor's ragdoll as null and wrote through it: crash 0xc0000005 at guest 0x70 on
# ModuleSystemWorker right after `create CoopPuppet_Child_Black` (crash-0116-b). So PresetTypeName goes, and
# of the player's UpdateComponentParam and MoveStateParam only the entries the default preset has stay
# (its UpdateComponents and MoveStateComponents, from the same file): InteractWithRagdoll (also a ragdoll
# user), PlayerOnGround and the other Player-only entries go.
BODY_DROP_KEYS = ("PresetTypeName",)
BODY_UPDATE_COMPONENTS = ("FrameSetup", "MoveStateUpdate", "Rotate", "JumpExtension", "FloatWater",
                          "AccumulateImpulse", "FollowSurfaceExtension", "FollowRagdoll", "ApplyVelocity")
BODY_MOVE_STATES = ("InAir", "OnGround", "Free")
CONTROLLER_SET_DIR = "Phive/ControllerSetParam/"
CONTROLLER_SET_SUFFIX = ".phive__ControllerSetParam.bgyml"
CHARACTER_DIR = "Phive/CharacterControllerParam/"
CHARACTER_SUFFIX = ".phive__CharacterControllerParam.bgyml"


def _chain(members, path):
    """A member and its in-pack `$parent` chain: [(member path, document)], the member first."""
    chain, seen = [], set()
    while path and path in members and path not in seen:
        seen.add(path)
        doc = byml.loads(members[path])
        if not isinstance(doc, dict):
            break
        chain.append((path, doc))
        path = ref_to_member(doc.get("$parent"))
    return chain


def _merged_chain(members, path):
    """A member with its in-pack `$parent` chain merged (child wins)."""
    out = {}
    for _, doc in reversed(_chain(members, path)):
        out.update({k: v for k, v in doc.items() if k != "$parent"})
    return out


def chain_entry(table, paths, data, members=None):
    """The size-table entry of a file we made from the game's files `paths` (a member and the `$parent`s merged
    into it): the sum of their entries, or the file's bytes and the margin when that is more. The game parses
    a param in a heap of its entry, and each game file's entry is sized for that file only, so a merged file
    needs the room of every file it holds. With the top file's entry alone the child puppet's body (its
    character controller is Player_Child's merged with Player's) ran out of heap at its InteractWithRagdoll
    object (factory main+0x107dd10, game__physics__CharacterUpdateInteractWithRagdollParam): a null pointer
    and a crash in GeneralFormatAsync_ when the puppet loaded (crash-0116-a; the ActorParam's case was
    issue 111).

    With `members` (the pack the paths are in), a file longer than the game's files it was made from also gets
    room for what it grew by (grown_room): the entries are sized for the game's bytes, and our file is all in the
    same heap. rc17 (crash-age-0130): CoopNative_Adult's ControllerSet is the game's Player one (15,256 bytes,
    entry 34,160) with its sensor and body paths renamed to the copy's own, 15,560 bytes on the same 34,160: the
    first adult copy made in a game ran out of heap (a null 0x58-byte object, factory main+0xddb850) and crashed
    GeneralFormatAsync_."""
    entries = sum(table.get(p) or 0 for p in paths)
    room = entries + grown_room(members, paths, data) if entries else 0
    return max(room, len(data) + PACK_SIZE_MARGIN)


def grown_room(members, paths, data):
    """The room a file made from the game's `paths` needs above their entries: 0 when it is no longer than they
    are (or `members` is None: unknown); else twice what it grew by (its bytes, and a parsed copy of the longer
    names) and the margin."""
    if members is None:
        return 0
    held = sum(len(members[p]) for p in paths if p in members)
    grown = len(data) - held if held else 0
    return 2 * grown + PACK_SIZE_MARGIN if grown > 0 else 0


def grown_entry(table, path, members, data):
    """The size-table entry of a game file we changed in place (`members`: the pack before, `data`: its new bytes):
    its entry plus the room it grew by (chain_entry), never less than it was. rc12 (crash-20261202T1410*):
    Player_Child's ActorParam got a LiftableRef (2,264 -> 2,368 bytes) on the game's 8,376 entry, taken as
    max(entry, bytes + margin) = 8,376: its parse ran out of heap at the save load (the byml map's node pool a
    null, main+0x668eb8 'stp xzr, xzr, [x1]' with x1 = 0) and both games crashed in BaseProcCreateAndDeleteThread."""
    return max(table.get(path) or 0, chain_entry(table, [path], data, members))


def chain_paths(members, path):
    """The member paths chain_entry sizes a merge of `path` by: the member and its in-pack `$parent`s."""
    return [p for p, _ in _chain(members, path)] or [path]


# The copy's main matter body is a character's, not the player's (native puppets N1b, 2026-11-28). Link's own
# (Player_Child -> Player -> ProjectBase: LayerEntity Player, Mass 10, ContactMassScale 0.1) is meant to be moved by
# his own controller; a placed NPC's (Npc_Hylia_MN_0XX -> Npc_Default, ResidentCommon: LayerEntity Character,
# SubLayerEntity NPC, Mass 60, ContactMassScalePushedCharacter / PushedObject 1000) is a body Link bumps into and
# cannot push. So the copy's body is Npc_Default plus Link's own shapes and water values; Npc_Default is not in
# the actor's pack: the game finds it by the `$parent` ref, as it does for every NPC.
MATTER_NPC_PARENT = "Work/Phive/CharacterMatterRigidBodyParam/Npc_Default.phive__CharacterMatterRigidBodyParam.gyml"
MATTER_MAIN = "MainMatterRigidBody"
MATTER_KEEP = ("Shapes", "MassForWater", "WaterEffectiveHeight")
MATTER_DIR = "Phive/CharacterMatterRigidBodyParam/"
MATTER_SUFFIX = ".phive__CharacterMatterRigidBodyParam.bgyml"


def npc_matter_body(player_matter):
    """The copy's main matter body from Link's merged one `player_matter`: Npc_Default's, with his shapes and water."""
    out = {"$parent": MATTER_NPC_PARENT}
    out.update({k: player_matter[k] for k in MATTER_KEEP if k in player_matter})
    return out


def _work_ref(member):
    """`Phive/X.phive__Y.bgyml` -> `Work/Phive/X.phive__Y.gyml` (how params name each other)."""
    return "Work/" + member[:-len(".bgyml")] + ".gyml"


def body_paths(actor):
    """The puppet's own (PhysicsParam, ControllerSetParam, CharacterControllerParam, main CharacterMatterRigidBodyParam)
    member paths."""
    return (f"{PHYSICS_DIR}{actor}{PHYSICS_SUFFIX}", f"{CONTROLLER_SET_DIR}{actor}{CONTROLLER_SET_SUFFIX}",
            f"{CHARACTER_DIR}{actor}{CHARACTER_SUFFIX}",
            f"{MATTER_DIR}{actor}{MATTER_SUFFIX}")


def body_character_controller(cct):
    """The body's character controller from the player's merged one `cct`: in Free (BODY_MOVE_STATE), on the
    game's default component preset (no PresetTypeName), with only the update and move-state params that
    preset has (BODY_UPDATE_COMPONENTS, BODY_MOVE_STATES). An emptied map is left out."""
    out = {k: v for k, v in cct.items() if k not in BODY_DROP_KEYS}
    for key, keep in (("UpdateComponentParam", BODY_UPDATE_COMPONENTS), ("MoveStateParam", BODY_MOVE_STATES)):
        if key not in out:
            continue
        kept = {k: v for k, v in (out[key] or {}).items() if k in keep} if isinstance(out[key], dict) else {}
        if kept:
            out[key] = kept
        else:
            del out[key]
    out["DefaultMoveState"] = BODY_MOVE_STATE
    return out


def pvp_sensors(cs, cs_src):
    """The player's `Tgt` sensor only, from its merged ControllerSet `cs` (`--puppet-pvp`, docs/native-puppets.md
    5.1): {ControllerSet key: the entries PVP_SENSORS names}. The `Atk` receipt, `ForArea`, the attack and
    chemical bodies are left out."""
    out = {}
    for key, names in PVP_SENSORS.items():
        field = "AliasSensor" if key == "AliasSensorList" else "Name"
        keep = [e for e in cs.get(key) or () if isinstance(e, dict) and e.get(field) in names]
        if not keep:
            raise BuildError(f"the player's ControllerSet {cs_src} has no {'/'.join(names)} in {key}")
        out[key] = keep
    return out


def puppet_body(members, player_components, actor, sensors=False, cloth_path=None):
    """The puppet's body files (`--puppet-body`): {member path: (bytes, the player's member it is cut from)}.
    `sensors`: the `_Pvp` copy's body, with the player's `Tgt` sensor (pvp_sensors). `cloth_path`: a Character
    Select character's own cloth (character_cloth), else Link's."""
    src = ref_to_member(player_components.get("PhysicsRef"))
    if not src or src not in members:
        raise BuildError("the player's ActorParam has no PhysicsRef in the pack")
    cs_src = ref_to_member(_merged_chain(members, src).get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise BuildError(f"the player's physics param {src} has no ControllerSet in the pack")
    cs = _merged_chain(members, cs_src)
    missing = [k for k in BODY_KEYS if k not in cs]
    if missing:
        raise BuildError(f"the player's ControllerSet {cs_src} has no {', '.join(missing)}")
    cct_src = ref_to_member(cs.get("PathCharacterController"))
    if not cct_src or cct_src not in members:
        raise BuildError(f"the player's ControllerSet {cs_src} has no character controller in the pack")
    cct = body_character_controller(_merged_chain(members, cct_src))
    phys_path, cs_path, cct_path, matter_path = body_paths(actor)
    own_cs = {k: cs[k] for k in BODY_KEYS if k in cs}
    own_cs.update(cloth_keys(cs, cs_src, cloth_path) if cloth_path else {k: cs[k] for k in CLOTH_KEYS if k in cs})
    # Only the contact collection the character controller names (Contact_0_cct); not the ragdoll's.
    user = cct.get("UserContactCollectionName")
    own_cs["CColEntityNamePathAry"] = [e for e in cs["CColEntityNamePathAry"]
                                       if isinstance(e, dict) and e.get("Name") == user]
    if not own_cs["CColEntityNamePathAry"]:
        raise BuildError(f"the player's ControllerSet {cs_src} has no contact collection {user!r}")
    own_cs["PathCharacterController"] = _work_ref(cct_path)
    extra = {}
    if sensors:
        own_cs.update(pvp_sensors(cs, cs_src))
        # Row 383: the target sensor and collection on an enemy's layer and mask (native_copy.pvp_targets), so our
        # Link's attacks reach the copy in the game's own collision.
        made = {}
        for path, t_src in native_copy.pvp_targets(members, actor, own_cs, PVP_SENSORS, made).items():
            extra[path] = (made[path], t_src)
    matter = []
    for e in own_cs["MatterRigidBodyNamePathAry"]:
        m_src = ref_to_member(e.get("FilePath")) if isinstance(e, dict) else None
        if isinstance(e, dict) and e.get("Name") == MATTER_MAIN and m_src in members:
            extra[matter_path] = (byml.dumps(npc_matter_body(_merged_chain(members, m_src))), m_src)
            e = dict(e, FilePath=_work_ref(matter_path))
        matter.append(e)
    own_cs["MatterRigidBodyNamePathAry"] = matter
    return {phys_path: (byml.dumps({"ControllerSetPath": _work_ref(cs_path)}), src),
            cs_path: (byml.dumps(own_cs), cs_src),
            cct_path: (byml.dumps(cct), cct_src), **extra}


def add_body(doc, player_components, members, actor, files, sensors=False, cloth_path=None):
    """Gives the puppet's ActorParam `doc` its body (puppet_body), with every member the body names."""
    own = puppet_body(members, player_components, actor, sensors, cloth_path)
    for path, (data, _) in own.items():
        files[path] = data
        files.update(collect_members(members, byml.loads(data)))
    doc["Components"]["PhysicsRef"] = "?" + body_paths(actor)[0]
    return own


# Row 313 (owner 2026-11-27: "link puppets have no cloth physics so things like his cap are static"). Root cause: the
# game's cloth (Link's hair, cap/hood, belt, sleeves...) is part of an actor's Physics component (slot 10, table +0x50):
# its ControllerSet's Cloth/ClothList/ClothAdvandecOption/ClothReaction (Player_Child: Phive/ControllerSetParam/
# Player_Child, ClothList Default = Work/Phive/Cloth/Player_Child.phcl). The puppet's Physics was InterestSpotActor's
# (perception, its ControllerSet empty) or none at all, so the game never made a cloth for it and the cap hangs as
# posed. So every puppet now gets a Physics of its own whose ControllerSet holds Link's four cloth keys and nothing
# else of his body (no character controller, shape, sensor or ragdoll: it still collides with nothing). This is
# v1-puppet-components f475fba05 (review OK, GO'd for 0.11.3 on 2026-11-15, but merged only into v1-main and never
# into the release line) brought onto today's pack. With perception the param stays InterestSpotActor's (its fields and
# $parent kept) and the cloth goes into its (empty) ControllerSet. `--puppet-body` already carries the cloth.
# Character Select: the mod's code builds the local player's cloth path at run time from the pick ("Work/Phive/Cloth/
# Player_" + "?????.phcl" in its exefs patch), and its romfs has one Phive/Cloth/Player_<Age>_C<two letters>
# .Nin_Ounce_NVN2.bphcl per character (letters A-P = the number in base 16: C002 -> CAC). A character puppet names
# its character's file in its ClothList, so it gets the same cloth as that character's own player; a character
# without a file of its own (Link, Retro Link, Gibdo, ReDead, Hylia_MN_004, Hylia_MX_003 in v0.2.2) keeps Link's.
CLOTH_FILE_SUFFIX = ".Nin_Ounce_NVN2.bphcl"


def character_cloth_name(variant, file):
    """The Character Select mod's cloth name of character `file`: Player_<variant>_C<two letters, A-P in base 16>."""
    if not 0 <= file < 256:
        raise BuildError(f"character number {file} has no cloth name")
    return f"Player_{variant}_C{chr(65 + file // 16)}{chr(65 + file % 16)}"


def character_cloth(variant, file, has_file):
    """The ClothList path of character `file`'s own cloth when the mod has its file (`has_file(romfs rel path)`), else
    None (the puppet keeps Link's)."""
    name = character_cloth_name(variant, file)
    if not has_file(f"Phive/Cloth/{name}{CLOTH_FILE_SUFFIX}"):
        return None
    return f"Work/Phive/Cloth/{name}.phcl"


def cloth_keys(cs, cs_src, cloth_path=None):
    """CLOTH_KEYS of a merged ControllerSet `cs`, with every ClothList entry on `cloth_path` when one is given."""
    cloth = {k: cs[k] for k in CLOTH_KEYS if k in cs}
    if "Cloth" not in cloth or "ClothList" not in cloth:
        raise BuildError(f"the player's ControllerSet {cs_src} has no Cloth/ClothList")
    if cloth_path:
        entries = [e for e in cloth["ClothList"] if isinstance(e, dict) and "Path" in e]
        if not entries:
            raise BuildError(f"the player's ControllerSet {cs_src} has no ClothList path")
        cloth["ClothList"] = [{**e, "Path": cloth_path} if isinstance(e, dict) and "Path" in e else e
                              for e in cloth["ClothList"]]
    return cloth


def player_controller_set(members, player_components):
    """(the player's ControllerSet member path, the set with its `$parent` chain merged)."""
    src = ref_to_member(player_components.get("PhysicsRef"))
    if not src or src not in members:
        raise BuildError("the player's ActorParam has no PhysicsRef in the pack")
    cs_src = ref_to_member(_merged_chain(members, src).get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise BuildError(f"the player's physics param {src} has no ControllerSet in the pack")
    return src, cs_src, _merged_chain(members, cs_src)


def cloth_paths(actor):
    """The puppet's own (PhysicsParam, ControllerSetParam) member paths (the same names as its body's)."""
    return body_paths(actor)[:2]


def puppet_cloth(members, player_components, actor, base=None, cloth_path=None):
    """The puppet's own cloth Physics: {member path: (bytes, the player's member it stands in for)}, the PhysicsParam
    first. `base`: {member path: bytes} of the Physics the puppet has already (perception's PhysicsParam and its empty
    ControllerSet): the param's fields stay and the cloth goes into its set. `cloth_path`: a character's own cloth."""
    src, cs_src, cs = player_controller_set(members, player_components)
    cloth = cloth_keys(cs, cs_src, cloth_path)
    own_phys, own_cs = {}, {}
    if base:
        base_phys = next(p for p in base if p.startswith(PHYSICS_DIR))
        own_phys = byml.loads(base[base_phys])   # as it is ($parent too): only its ControllerSetPath changes
        base_cs = ref_to_member(own_phys.get("ControllerSetPath"))
        if base_cs in base:
            own_cs = byml.loads(base[base_cs]) or {}
            if "$parent" in own_cs:
                raise BuildError(f"{base_cs} has a $parent")
        clash = sorted(set(own_cs) & set(cloth))
        if clash:
            raise BuildError(f"{base_phys}'s ControllerSet has {', '.join(clash)} already")
    own_cs.update(cloth)
    phys_path, cs_path = cloth_paths(actor)
    own_phys["ControllerSetPath"] = _work_ref(cs_path)
    return {phys_path: (byml.dumps(own_phys), src), cs_path: (byml.dumps(own_cs), cs_src)}


def cloth_base(doc, files):
    """{member path: bytes} of the Physics the puppet's ActorParam `doc` names already (its param and set), or None."""
    have = ref_to_member(doc["Components"].get("PhysicsRef"))
    if not have:
        return None
    if have not in files:
        raise BuildError(f"the puppet's PhysicsRef {have} is not in its pack")
    base = {have: files[have]}
    cs = ref_to_member(byml.loads(files[have]).get("ControllerSetPath"))
    if cs in files:
        base[cs] = files[cs]
    return base


def add_cloth(doc, player_components, members, actor, files, cloth_path=None):
    """Gives the puppet's ActorParam `doc` its own cloth Physics (puppet_cloth), on top of the Physics it has
    (perception's) when it has one. Adds the files and every member the cloth names to `files`."""
    own = puppet_cloth(members, player_components, actor, cloth_base(doc, files), cloth_path)
    for path, (data, _) in own.items():
        files[path] = data
    files.update(collect_members(members, byml.loads(own[cloth_paths(actor)[1]][0])))
    doc["Components"]["PhysicsRef"] = "?" + cloth_paths(actor)[0]
    return own


# Native puppets phase 3 (docs/native-puppets.md "Lifting another player", `--puppet-liftable`, on in the kit).
# Owner rule (2026-12-14, build-carry-any-age-0144; young-only since 2026-11-19): every player carries every other
# player, whatever either age, each carried as Link carries Ruto in Jabu-Jabu. So every puppet, child and adult
# (CoopPuppet_Child*, CoopPuppet_Adult*: LIFTABLE_VARIANTS) gets a LiftableRef, and it is Ruto's own
# (LIFTABLE_SOURCE, Npc_Zora_Ruto_Child_001: Component/LiftableParam/NpcZoraRutoChild; her LiftableType, lift
# and put offsets, weight 19 and SpecialDeal), its `$parent` chain merged as far as her pack holds it. Link's own
# lifter then lifts the copy as it lifts Ruto: the game picks Link's Ruto set by the LiftableType (Player_Child
# and Player_Adult AS: Lift_Ready_Ruto, Lift_Up_Ruto, Pose_Ruto / _Run / _Caution, Lift_Put_Ruto,
# Lift_Throw_Ruto). Both sizes take the same param: the game's Lifter puts the Liftable at Ruto's LiftPosOffset from
# the lifter's own hand bone, so a carried player's feet are in the carrier's raised hands and its body over the
# carrier's head whatever either size (the bone moves with the carrier; the carried size only adds height). The hook
# (coop_lift_player.h, LICHII_COOP_LIFT_PLAYER=1) sees the lift and asks the lifted player's game. Not run in a
# game yet: whether a lifter takes Ruto's LiftGrade on a copy without her AI, and what SpecialDeal,
# IsResetBehaviorModeOnThrown and KeepSensorHitToParent do there, are phase 3's UNKNOWNs.
LIFTABLE_SOURCE = "Npc_Zora_Ruto_Child_001"
LIFTABLE_VARIANTS = ("Child", "Adult")


def liftable_param(source_members):
    """Ruto's LiftableRef param: (its member path, the param with its in-pack `$parent` chain merged),
    or None when LIFTABLE_SOURCE's pack has none."""
    try:
        comps = flatten_actor_param(source_members, LIFTABLE_SOURCE)
    except BuildError:
        return None
    src = ref_to_member(comps.get("LiftableRef"))
    if not src or src not in source_members:
        return None
    return src, _merged_chain(source_members, src)


def liftable_path(actor, src):
    """The puppet's own liftable param, beside Ruto's: `<dir>/<actor>.<her file kind>`."""
    head, _, base = src.rpartition("/")
    return f"{head}/{actor}.{base.split('.', 1)[1]}"


def add_liftable(doc, actor, files, liftable):
    """Gives the puppet's ActorParam `doc` a LiftableRef of its own (`liftable`: liftable_param()).
    Returns (member path, bytes, Ruto's member it is cut from)."""
    src, param = liftable
    path = liftable_path(actor, src)
    data = byml.dumps(param)
    files[path] = data
    doc["Components"]["LiftableRef"] = "?" + path
    return path, data, src


# Carry seat (reports/carry-design-b.md, MERGED PLAN; P0 probe branch carry-seat-p0): the young puppet gets a
# RidableRef of its own, so the held player's real Link can RIDE it as Link rides Morpha's tentacle or a Like Like
# (Link's own RiderParam/Player accepts both seat types; the game replaces his main body while he rides). Two seats
# at the Lifter's own bind bone (PlayerLifterParam Default: Weapon_R) with Ruto's LiftPosOffset: seat 0 Morpha's
# type, seat 1 the Like Like's; the probe picks one. IsCheckSafeGetOff / IsWarpWhenNoSafe as both enemies have.
CARRY_SEAT_BONE = "Weapon_R"
CARRY_SEAT_OFFSET = {"X": 0.0, "Y": -0.002199999988079071, "Z": 0.05008000135421753}  # Ruto's LiftPosOffset
CARRY_SEAT_TYPES = (4045965626, 1659278454)  # Enemy_DungeonBoss_Morpha_Tentacle, Enemy_LikeLike RidableParam


def carry_seat_param():
    return {
        "IsCheckSafeGetOff": True,
        "IsWarpWhenNoSafe": True,
        "Seats": [{"RidableType": byml.UInt(t), "SaddleBoneName": CARRY_SEAT_BONE,
                   "SaddleOffset": dict(CARRY_SEAT_OFFSET)} for t in CARRY_SEAT_TYPES],
    }


# fix-crash-evidence-0144 (rca-crash-create-80692278-0144-2): the seat is made only when the seat ride can run
# (`--puppet-carry-seat`, off by default; the carry-seat probe's pack passes it with LICHII_COOP_CARRY_SEAT). The ride
# is off (coop_lift_player.h KILL SWITCH), and an unused Ridable on every young copy was the component whose delete
# crashed the owner's game (BaseProcCreateAndDeleteThread, a delegate at Ridable+0x180 overwritten).
def add_carry_seat(doc, actor, files):
    """Gives the puppet's ActorParam `doc` a RidableRef of its own (carry_seat_param). Returns (member path, bytes)."""
    path = f"Component/RidableParam/{actor}.game__component__RidableParam.bgyml"
    data = byml.dumps(carry_seat_param())
    files[path] = data
    doc["Components"]["RidableRef"] = "?" + path
    return path, data


# Native puppets phase 4 (docs/native-puppets.md section 5, `--puppet-pvp`, on in the kit: its pack passes it; implies
# `--puppet-body`): beside each puppet a second actor, `<puppet>_Pvp`, that the hook makes only while PvP is on
# between two games that run PvP on real bodies (LICHII_COOP_PVP_NATIVE=1). It has the player's own SensorHit,
# Life, Reaction and Target params; its body has the player's `Tgt` sensor only; it carries the player's
# AttackParam rows (5.3 A, option i); and it has an attention sender of its own whose LockOn and AutoAim clients
# are cut from EnemyCommon's (ATTENTION_SOURCE's pack), so Z-targeting and aim assist find it as they find an
# enemy. The plain puppet stays byte for byte as before. Not run in a game yet (UNKNOWNs U1-U7, docs 5.8).
PVP_SUFFIX = "_Pvp"
PVP_COMPONENTS = ("SensorHitRef", "LifeRef", "ReactionRef", "TargetRef")
PVP_SENSORS = {"CColSensorNamePathAry": ("Tgt",), "ControllerSensorNamePathAry": ("Tgt",),
               "RigidBodySensorNamePathAry": ("Body_Tgt",), "AliasSensorList": ("Tgt",)}
ATTENTION_SOURCE = "Enemy_Amos"
ATTENTION_CLIENTS = ("LockOn", "AutoAim")
ATTENTION_CLIENT_DIR = "Attention/ClientParam/"
ATTENTION_CLIENT_SUFFIX = ".game__attention__ClientParam.bgyml"
ATTENTION_SENDER_DIR = "Component/AttentionSenderParam/"
ATTENTION_SENDER_SUFFIX = ".game__component__AttentionSenderParam.bgyml"
ATTACK_PARAM_DIR = "GameBalance/AttackParam/"
ATTACK_PARAM_SUFFIX = ".game__gamebalance__AttackParam.bgyml"


def pvp_name(actor):
    return actor + PVP_SUFFIX


# PvP gap 3 (pvp-cursor, OWNER 12-01 "make PvP perfect"): a player you lock on gets the game's ENEMY lock-on cursor
# while PvP is on. The cursor manager's update (main+0x20ffc0) takes the enemy look when HasTag(target,
# "LockOnCursorAsEnemy") (main+0x2c3a60 at main+0x2108e0); the tag lives in RSDB/Tag.Product.<v>.rstbl.byml.zs
# (tag_table.py), which the pack never touched, so no puppet had it. Every `_Pvp` actor the pack makes (puppets, their
# twins, the native copies' CoopNative_*_Pvp) gets a row with that tag. The hook makes a `_Pvp` actor only while PvP is
# on (coop_pvp_native_game.cpp Frame: CoopPvp::On() and the player up -> SetPvpCopies), so friendly co-op and a downed
# player keep the plain actor and the game's normal cursor. A romfs without the table, or one this cannot read, makes
# the pack without it (a note): the cursor stays the normal one, nothing else changes.
def pvp_cursor_tags(romfs, dicts, table, new_rows, log):
    """(the tag table's path, its new bytes) with LockOnCursorAsEnemy on every `_Pvp` actor of `new_rows` (the new
    ActorInfo row ids), its size-table entry raised as the ActorInfo's; None when there is no `_Pvp` actor or no table."""
    from . import tag_table
    actors = sorted({r for r in new_rows if r.endswith(PVP_SUFFIX)})
    if not actors:
        return None
    hits = sorted(glob.glob(os.path.join(romfs, tag_table.GLOB)))
    if len(hits) != 1:
        log(f"note: {len(hits)} files for {tag_table.GLOB}: the _Pvp players keep the normal lock-on cursor")
        return None
    path = hits[0]
    try:
        old = dicts.decompress(read(path))
        new, added = tag_table.with_tag(old, actors)
    except (ValueError, KeyError, IndexError, struct.error) as e:   # (TagError, BymlError and zstd's are ValueErrors)
        log(f"note: {rel(romfs, path)}: {e}: the _Pvp players keep the normal lock-on cursor")
        return None
    key = strip_zs(rel(romfs, path))
    size = table.get(key)
    if size is None:
        log(f"note: the size table has no {key}: the _Pvp players keep the normal lock-on cursor")
        return None
    table.set(key, size + max(0, len(new) - len(old)) + PACK_SIZE_MARGIN)
    log(f"{rel(romfs, path)}: {tag_table.LOCK_ON_ENEMY} on {len(actors)} _Pvp actors ({len(added)} new rows)")
    return path, new


ELINK_GLOB = ("ELink2", "elink2.Product.*.belnk.zs")
STATIC_EFFECT_GLOB = ("Effect", "static.*.vsetb.byml.zs")


EFFECT_LIST_GLOB = ("Effect", "EffectFileInfo.Product.*.byml.zs")
ELEMENT_EFFECT_GLOBS = tuple(("Effect", f"{name}.*.vsetb.byml.zs") for name in weapon_looks.ELEMENT_FILES)


def static_effect_sets(romfs, dicts):
    """The set names of the game's always-loaded effect file (Effect/static.*.vsetb.byml: Esets), or None."""
    hits = sorted(glob.glob(os.path.join(romfs, *STATIC_EFFECT_GLOB)))
    if len(hits) != 1:
        return None
    return {str(s) for s in byml.loads(dicts.decompress(read(hits[0])))["Esets"]}


def element_effect_list(romfs, dicts, table, log, base=None):
    """(the EffectFileInfo file's path, its new bytes, the added files' set names): the game's list of effect files it
    loads at its start (StaticEsetb, in the game: just "static") with weapon_looks.ELEMENT_FILES added, and their
    textures in StaticTexture. The game takes the list as a list (main+0xca2710 registers each name, main+0x3bd07d0
    looks a set up in the asset's own file and then in each of them), and an actor with the same file shares it.
    base: another list to add to (a skin's own copy), else the game's. None, with a line, when a file is missing."""
    hits = sorted(glob.glob(os.path.join(romfs, *EFFECT_LIST_GLOB)))
    try:
        if len(hits) != 1:
            raise ValueError(f"{len(hits)} files for {'/'.join(EFFECT_LIST_GLOB)}")
        path = hits[0]
        game = dicts.decompress(read(path))
        info = byml.loads(dicts.decompress(read(base)) if base else game)
        files, textures = info["StaticEsetb"], info["StaticTexture"]
        listed, loaded, sets = {str(f) for f in files}, {str(t) for t in textures}, set()
        for name, parts in zip(weapon_looks.ELEMENT_FILES, ELEMENT_EFFECT_GLOBS):
            found = sorted(glob.glob(os.path.join(romfs, *parts)))
            if len(found) != 1 or name not in info["BinaryDict"]:
                raise ValueError(f"no single {'/'.join(parts)}")
            effects = byml.loads(dicts.decompress(read(found[0])))
            sets |= {str(s) for s in effects["Esets"]}
            if name not in listed:
                files.append(name)
            for t in effects["Textures"]:
                if str(t["name"]) not in loaded:
                    loaded.add(str(t["name"]))
                    textures.append(str(t["name"]))
        new = byml.dumps(info)
        key = strip_zs(rel(romfs, path))
        size = table.get(key)
        if size is None:
            raise ValueError(f"the size table has no {key}")
    except (ValueError, KeyError, IndexError, TypeError, struct.error) as e:
        log(f"note: the element effect files are not loaded: {e}")
        return None
    table.set(key, size + 2 * max(0, len(new) - len(game)) + PACK_SIZE_MARGIN)
    log(f"{rel(romfs, path)}: {len(files)} effect files loaded at the start (+{len(new) - len(game)} bytes)")
    return path, new, sets


def weapon_look_elink(romfs, dicts, table, log, element_sets=()):
    """(the ELink2 file's path, its new bytes) with the weapon-look keys (weapon_looks.py: Coop_Look_Frost / _Flame /
    _Storm / _Edge / _Powder on each held piece's own ELink user, design-trial-weapon-looks-0144 P1 + P4), its
    size-table entry raised by twice
    what it grew and the margin. element_sets: the sets element_effect_list adds to the always-loaded ones (none:
    the auras and the powers only). None (the game's own file is used, no look at all) when the file, the
    static effect file or its entry is missing, or the file is one this reader does not give back byte for byte."""
    hits = sorted(glob.glob(os.path.join(romfs, *ELINK_GLOB)))
    if len(hits) != 1:
        log(f"note: {len(hits)} files for {'/'.join(ELINK_GLOB)}: the weapons show no element look")
        return None
    path = hits[0]
    try:
        old = dicts.decompress(read(path))
        e = elink.ELink(old)
        if e.write() != old:
            raise elink.ELinkError("the reader does not give this file back byte for byte")
        static = static_effect_sets(romfs, dicts)
        if static is None:
            raise elink.ELinkError("no single " + "/".join(STATIC_EFFECT_GLOB))
        if not element_sets:   # (no list: said by element_effect_list; the auras and the powers use the static file only)
            log("note: the weapons show no element look")
        added = weapon_looks.apply(e, static | set(element_sets), log, weapons=bool(element_sets))
        added += power_looks.apply(e, static, log)   # (Link's own users: the Trial powers' Coop_Power_* keys)
        new = e.write()
        elink.ELink(new).check()
    except (ValueError, KeyError, IndexError, struct.error) as e:   # (ELinkError, BymlError, zstd's: ValueErrors)
        log(f"note: {rel(romfs, path)}: {e}: the weapons show no element look")
        return None
    if not added:
        return None
    key = strip_zs(rel(romfs, path))
    size = table.get(key)
    if size is None:
        log(f"note: the size table has no {key}: the weapons show no element look")
        return None
    table.set(key, size + 2 * max(0, len(new) - len(old)) + PACK_SIZE_MARGIN)
    log(f"{rel(romfs, path)}: {len(added)} look keys on {len({u for u, _ in added})} users (weapon looks + upgrade aura + powers) "
        f"(+{len(new) - len(old)} bytes)")
    return path, new


# Row 367 (0.13.0 rc15 crash, reports/crash-pvp-367.md): the `_Pvp` copy had the player's LifeParam as it is. Its
# DamageParameters says DamageCalculatorExtensionType and GuardCalculatorExtensionType "Player" (murmur3 145979025),
# its HealParameters HealCalculatorExtensionType "Player". With them the game's Life set-up (main+0x2e44600, its
# second switch, case 3) makes a Player-only helper (vtable main+0x4b606c0) whose update (main+0x5ede40) reads the
# actor's Player part ([[actor + 0x270] + 0x358]) with no null check. A puppet has no Player part: on its first calc
# frame the game read guest 0x1634 and wrote guest 0x1c5f (the owner's log, BaseProcExecutor4). So the copy gets a
# LifeParam of its own: the player's damage rates (path B counts by them), every calculator extension "None"
# (murmur3 3069107721, the value of 120 / 228 of the game's own DamageParameters, Fairy's among them), no
# HealParameters (its one key is the heal extension "Player"; 459 of the game's 478 LifeParams name none), and no
# save sync (LifeGameDataSyncParam: the player's life would be this game's save hearts, native_copy.LIFE_SYNC_KEY).
PVP_LIFE_EXTENSIONS = {"DamageParameters": ("DamageCalculatorExtensionType", "GuardCalculatorExtensionType")}
PVP_LIFE_DROP = {"LifeParameters": (native_copy.LIFE_SYNC_KEY,)}
PVP_LIFE_UNNAMED = ("HealParameters",)
EXTENSION_NONE = 3069107721  # murmur3("None")


def pvp_life(members, life_src, actor):
    """The `_Pvp` copy's own LifeParam and the Life params it names: {member path: (bytes, the member it is cut
    from)}, the LifeParam first (row 367: nothing in it needs a Player part)."""
    try:
        life = native_copy._merged(members, life_src)
        own = {}
        for key in PVP_LIFE_UNNAMED:
            life.pop(key, None)
        for key in ("DamageParameters", "LifeParameters"):
            src = native_copy._ref(life.get(key))
            if not src or src not in members:
                raise BuildError(f"the player's LifeParam {life_src} has no {key} in the pack")
            doc = native_copy._merged(members, src)
            for k in PVP_LIFE_EXTENSIONS.get(key, ()):
                doc[k] = byml.UInt(EXTENSION_NONE)
            for k in PVP_LIFE_DROP.get(key, ()):
                doc.pop(k, None)
            dst = native_copy._own_path(src, actor)
            own[dst] = (byml.dumps(doc), src)
            life[key] = native_copy._work(dst)
    except native_copy.NativeCopyError as e:
        raise BuildError(str(e)) from e
    return {pvp_life_path(life_src, actor): (byml.dumps(life), life_src), **own}


def pvp_life_path(life_src, actor):
    """The `_Pvp` copy's own LifeParam member path (Component/LifeParam/<actor>_Player...)."""
    return native_copy._own_path(life_src, actor)


# Row 317 safety net (lift-create-0121-2): beside each lifting copy (LIFTABLE_VARIANTS, --puppet-liftable) a
# twin `<copy>_NoLift` (before a `_Pvp`: CoopPuppet_Child_NoLift_Pvp) built with liftable=None and no body of its own
# (a `_Pvp` twin keeps its PvP body): the config of every run that made young puppets (cloth-313, puppet-run-307).
# In 0.13.0 rc1 the game dropped every create of the young copy with the lift pieces (state 4), so the other player's
# Link never showed; the hook (coop_puppet.cpp Director::LiftDropped) switches a player to the twin after 3 drops.
NOLIFT_SUFFIX = "_NoLift"


def nolift_name(actor):
    return actor + NOLIFT_SUFFIX


# puppet-carry-0121 (row 7): Ruto's carried pose (asb_carry: the carry AS root, the AnimationParam retargeting Ruto's
# clips, and her animation project's skeleton RUTO_SKELETON) goes on a twin of its own beside each lifting young copy,
# `<copy>_Carry` (before a `_Pvp`), never on the copy itself: the copy stays as 0.13.0 rc2 made it (its Links were
# seen). The hook (coop_puppet.cpp Director::CarryDropped) shows the twin and goes back to the copy for the session the
# first time the game drops a twin it never made: a carried copy then plays Link's own Eaten, as before.
CARRY_SUFFIX = "_Carry"


def carry_name(actor):
    return actor + CARRY_SUFFIX


def _client_src(client):
    return f"{ATTENTION_CLIENT_DIR}EnemyCommon_{client}{ATTENTION_CLIENT_SUFFIX}"


def attention_clients(source_members):
    """EnemyCommon's LockOn and AutoAim client params, each with its in-pack `$parent` chain merged:
    {client: param}, or None when ATTENTION_SOURCE's pack lacks one."""
    if any(_client_src(c) not in source_members for c in ATTENTION_CLIENTS):
        return None
    return {c: _merged_chain(source_members, _client_src(c)) for c in ATTENTION_CLIENTS}


def attention_paths(actor):
    """The `_Pvp` copy's (sender param, {client: client param}) member paths."""
    return (f"{ATTENTION_SENDER_DIR}{actor}{ATTENTION_SENDER_SUFFIX}",
            {c: f"{ATTENTION_CLIENT_DIR}{actor}_{c}{ATTENTION_CLIENT_SUFFIX}" for c in ATTENTION_CLIENTS})


# pvp-aim-pos (row 382, pvp-study F2): Z-targeting, Navi and the lock-on camera read a target's points from its
# ActorPositionCalculatorParam. An enemy names them (Enemy_MiddleBoss_DarkLink: NaviPos / NextAttentionPos on
# Spine_2 + 0.75, LockOnCameraLookPos Root + 1.0); the player's own (Player_<Age> -> Player -> BattleTargetBase) names
# none, so on a `_Pvp` copy the lock-on cursor, Navi and the lock-on camera's look point sat at its feet. Each `_Pvp`
# copy gets its own calculator: the player's, plus Navi and the next-attention cursor over Skl_Root (a bone the
# player's own calculator names, so every Character Select skeleton has it) at player-tuned heights
# (1.5 / 2.25 were too high), and the lock-on camera (and bow lock-on) looking at the player's own AttackPos (Root +
# 0.8 child / 1.2 adult: the chest point the game itself aims at on Link).
PVP_POS_BONE = "Skl_Root"
PVP_NAVI_Y = {"Child": 1.125, "Adult": 1.75}   # exact in float32
PVP_NEXT_ATTENTION_ABOVE_NAVI = 0.125
POSITION_CALCULATOR_REF = "ActorPositionCalculatorRef"


def pvp_position_calculator(members, player_components, actor, age):
    """The `_Pvp` copy's own ActorPositionCalculatorParam (pvp-aim-pos): {member path: (bytes, the player's member it
    is cut from)}, at native_copy._own_path(the player's, actor)."""
    if age not in PVP_NAVI_Y:
        raise BuildError(f"no PvP Navi height for age {age!r}")
    src = ref_to_member(player_components.get(POSITION_CALCULATOR_REF))
    if not src or src not in members:
        raise BuildError(f"the player's ActorParam has no {POSITION_CALCULATOR_REF} in the pack")
    doc = _merged_chain(members, src)
    if not doc.get("AttackPosBone") or not isinstance(doc.get("AttackPosOffset"), dict):
        raise BuildError(f"the player's position calculator {src} has no AttackPosBone / AttackPosOffset")
    navi = PVP_NAVI_Y[age]
    zero = {"X": 0.0, "Y": 0.0, "Z": 0.0}
    doc.update({
        "NaviPosBone": PVP_POS_BONE, "NaviPosOffset": dict(zero), "NaviPosYOffset": navi,
        "NextAttentionPosBone": PVP_POS_BONE, "NextAttentionPosOffset": dict(zero),
        "NextAttentionPosYOffset": navi + PVP_NEXT_ATTENTION_ABOVE_NAVI,
        "LockOnCameraLookPosBone": doc["AttackPosBone"], "LockOnCameraLookPosOffset": dict(doc["AttackPosOffset"]),
        "BowLockOnCameraLookPosBone": doc["AttackPosBone"],
        "BowLockOnCameraLookPosOffset": dict(doc["AttackPosOffset"]),
    })
    return {native_copy._own_path(src, actor): (byml.dumps(doc), src)}


# Row 481 phase 2 (design-row481 P2-A + U4 N1-N3): Navi on a Z-targeted player. An enemy's GameParameterTable names a
# NaviAttentionParam whose CenterPosOffset lifts the centre she circles (romfs: Enemy_Stalchild (0, 0.7, 0), Enemy_Skulltula
# (0, 1.5, 0) + CenterPosRadiusOffset -0.4); the player's table names none (Player_Child -> Player), so on a PvP copy
# she circled its NaviPos itself: 0.54 m out beside the face, 0.96 m up (owner host log, 'navi state: ours ... target P2').
# Each PvP copy (plain `_Pvp` and native twin; nothing else) gets its own param: centre 0.6 m over NaviPos and a small
# arrive distance. U5 (design-row481 + review-0140-m 06:50 12-04): the 0.54 m ring is the class default AtArrivedDistance
# 0.5, which the target update uses for attention type 3 only (our player lock; c_026.cpp 22052-22077, every other type
# gets 0); 0.175 is the smallest value the game itself runs on a type-3 target (Scrub_Deku/Mad/Business). The -0.4
# CenterPosRadiusOffset of phase 2 is dropped (it explained nothing measured). Only these two keys: no HintEventName, no
# IsMoveAsEnemy, no $parent (class defaults). Both values are tuning constants (the owner's eye; 0.0 is the next try);
# NaviPos (the lock-on cursor's base, PVP_NAVI_Y) is not touched.
PVP_NAVI_CENTER_Y = 0.6
PVP_NAVI_ARRIVE = 0.175
NAVI_PARAM_DIR, NAVI_PARAM_SUFFIX = "GameParameter/NaviAttentionParam/", ".game__navi__NaviAttentionParam.bgyml"
GAME_PARAM_TABLE_REF = "GameParameterTableRef"
GAME_PARAM_TABLE_DIR = "GameParameter/GameParameterTable/"
GAME_PARAM_TABLE_SUFFIX = ".engine__actor__GameParameterTable.bgyml"
# Sizes: the param in the room of Skulltula's (the game's file with two offset keys plus a hint name: longer); the plain
# copy's first table in the room of the player's table chain (chain_entry), the twin's cut table as its other own files.
PVP_NAVI_SIZE_FROM = f"{NAVI_PARAM_DIR}Enemy_Skulltula{NAVI_PARAM_SUFFIX}"


def pvp_navi_param(actor):
    """(member path, bytes) of PvP copy `actor`'s own NaviAttentionParam (row 481 phase 2)."""
    doc = {"CenterPosOffset": [{"X": 0.0, "Y": PVP_NAVI_CENTER_Y, "Z": 0.0}],
           "AtArrivedDistance": PVP_NAVI_ARRIVE}
    return f"{NAVI_PARAM_DIR}{actor}{NAVI_PARAM_SUFFIX}", byml.dumps(doc)


def pvp_navi_table_path(actor):
    """The plain `_Pvp` copy's own GameParameterTable member path (pvp_navi_table)."""
    return f"{GAME_PARAM_TABLE_DIR}{actor}{GAME_PARAM_TABLE_SUFFIX}"


def pvp_navi_table(members, actor, cut_from=None, size_from=None):
    """{member path: (bytes, the member it is sized from)} of PvP copy `actor`'s GameParameterTable naming its own
    NaviAttentionParam, and the param itself (row 481 phase 2). Its path is the copy's GameParameterTableRef.
    The plain `_Pvp` copy (`cut_from` None) has no table (make_actor_param keeps no GameParameterTableRef): its
    first table, `<actor>`'s own, holds only the param (every other GameParameter component stays the class
    default, as before); sized from `size_from` (the player's table: its `$parent` chain, chain_entry). A native
    twin carries Player_<age>'s table (the real Link's, `cut_from`): an own cut copy of it, its `$parent` kept and
    only the param added (native_copy._own_path); the player's own table is never changed."""
    param_path, param = pvp_navi_param(actor)
    navi_ref = "?" + param_path
    if cut_from is not None:
        if cut_from not in members:
            raise BuildError(f"the player's {GAME_PARAM_TABLE_REF} {cut_from} is not in the pack")
        table = dict(byml.loads(members[cut_from]))
        table["Components"] = dict(table.get("Components") or {}, NaviAttentionParam=navi_ref)
        table_path, size_from = native_copy._own_path(cut_from, actor), cut_from
    else:
        table = {"Category": "GameParameterTableDefault", "Components": {"NaviAttentionParam": navi_ref}}
        table_path = pvp_navi_table_path(actor)
        size_from = size_from or table_path
    return {table_path: (byml.dumps(table), size_from), param_path: (param, PVP_NAVI_SIZE_FROM)}


def puppet_pvp(members, player_components, actor, clients, age):
    """The `_Pvp` copy's own files besides its body: {member path: (bytes, the member it is cut from)}."""
    missing = [k for k in PVP_COMPONENTS if ref_to_member(player_components.get(k)) not in members]
    if missing:
        raise BuildError(f"the player's ActorParam has no {', '.join(missing)} in the pack")
    sender, client_paths = attention_paths(actor)
    own = {path: (byml.dumps(clients[c]), _client_src(c)) for c, path in client_paths.items()}
    own[sender] = (byml.dumps({"ClientList": [_work_ref(client_paths[c]) for c in ATTENTION_CLIENTS]}),
                   f"{ATTENTION_SENDER_DIR}EnemyCommon{ATTENTION_SENDER_SUFFIX}")
    own.update(pvp_life(members, ref_to_member(player_components["LifeRef"]), actor))  # row 367
    own.update(pvp_position_calculator(members, player_components, actor, age))  # pvp-aim-pos
    own.update(pvp_navi_table(members, actor, size_from=ref_to_member(
        player_components.get(GAME_PARAM_TABLE_REF))))  # row 481 phase 2: Navi over the head
    react_src = ref_to_member(player_components["ReactionRef"])
    try:
        own[pvp_reaction_path(react_src, actor)] = (byml.dumps(native_copy.pvp_reaction(members, react_src)),
                                                    react_src)  # row 383
    except native_copy.NativeCopyError as e:
        raise BuildError(str(e)) from e
    return own


def pvp_reaction_path(reaction_src, actor):
    """The `_Pvp` copy's own ReactionParam member path (native_copy.pvp_reaction, row 383)."""
    return native_copy._own_path(reaction_src, actor)


def add_pvp(doc, player_components, members, actor, files, clients, age):
    """Gives the `_Pvp` copy's ActorParam `doc` the player's PVP_COMPONENTS (its Life one of its own, pvp_life; its
    Reaction one of its own, native_copy.pvp_reaction: an enemy's hit effect and sound, row 383),
    the player's AttackParam rows, an attention sender of its own (puppet_pvp) and its first GameParameterTable, naming
    its own NaviAttentionParam (pvp_navi_table, row 481 phase 2). Returns puppet_pvp's files."""
    for k in PVP_COMPONENTS:
        if k == "LifeRef":
            doc["Components"][k] = "?" + pvp_life_path(ref_to_member(player_components[k]), actor)  # row 367
            continue
        if k == "ReactionRef":
            doc["Components"][k] = "?" + pvp_reaction_path(ref_to_member(player_components[k]), actor)  # row 383
            continue
        doc["Components"][k] = player_components[k]
        files.update(collect_members(members, {k: player_components[k]}))
    for path in sorted(members):
        if path.startswith(ATTACK_PARAM_DIR) and path.endswith(ATTACK_PARAM_SUFFIX):
            files[path] = members[path]
    own = puppet_pvp(members, player_components, actor, clients, age)
    for path, (data, _) in own.items():
        files[path] = data
    doc["Components"]["AttentionSenderRef"] = "?" + attention_paths(actor)[0]
    calc = native_copy._own_path(ref_to_member(player_components[POSITION_CALCULATOR_REF]), actor)
    doc["Components"][POSITION_CALCULATOR_REF] = "?" + calc  # pvp-aim-pos
    doc["Components"][GAME_PARAM_TABLE_REF] = "?" + pvp_navi_table_path(actor)  # row 481 phase 2 (its first table)
    return own


# Row 317 (a): the game's own A prompt "Lift" at a young copy. The game offers a lift only through an attention client
# whose ActionType is Lift: Ruto's is `NpcZoraRutoChild_Grab` (romfs Npc_Zora_Ruto_Child_001's pack, her
# AttentionSenderParam's 6th client: ActionType 1217591945 = murmur3 "Lift", CheckAffiliation 145979025 = murmur3
# "Player": only a player may lift). The LiftableRef alone (add_liftable) gives no such client, so the game never
# offered Lift at a copy: no do action, no HUD label. With --puppet-liftable the young plain copy gets an attention
# sender of its own whose one client is cut from Ruto's (its in-pack `$parent` chain merged). The game then writes its
# do action, shows its own "Lift" on A, and Link's own lifter lifts. Row 312 (lift-child-312): a young `_Pvp` copy's
# own sender (LockOn and AutoAim, add_pvp) gets the same Lift client as a third client. Before, the `_Pvp` copy kept
# its sender unchanged, and since rc17 (PvP on by default) every young copy shown is a `_Pvp` one: the game never
# offered Lift at any player (rc17f hand-shots-0121-6, p4/lift2-before-A). Ruto's own sender holds six clients, so a
# sender with several clients is the game's own shape. Not run in a game yet: probe P1 (reports/carry-revive-317.md).
LIFT_CLIENT_SRC = f"{ATTENTION_CLIENT_DIR}NpcZoraRutoChild_Grab{ATTENTION_CLIENT_SUFFIX}"
LIFT_ACTION_TYPE = 1217591945  # murmur3("Lift"): the client's ActionType
# Row 312 (lift-child-312-3, the fourth gate): Ruto's Lift client holds four checks, CheckType AreaFan (2867159376),
# EachOtherArea (598285146), Line (136736535) and BlackBoard (3080474370 = murmur3 "BlackBoard") whose
# CheckBlackBoard.BlackBloardName is "IsLiftable": a bool of HER blackboard (Npc_Zora_Ruto_Child_001's BlackboardRef,
# BlackboardParamTable/NpcZoraRutoChild), which her own AI sets (AI/NpcZoraRutoChild.*.ainb name it). A copy has no
# BlackboardRef and no AI of its own (ActorLogicSimpleActor), so that check could never pass on any copy (plain,
# `_Pvp`, `_Carry`): the game never offered Lift at a player (rc17j hand-shots-0121-7: state prompt 'Empty' beside a
# copy whose Lift client was in place, read from the kit's CoopPuppet_Child_Red_Carry_Pvp pack). The copy's
# liftability is decided by the copy's own rules instead (every lifting copy gets the client; the lifted game says no
# while busy: CoopLiftPlayer::Victim::Ask), so the cut client keeps every check but the blackboard ones.
LIFT_CHECK_BLACKBOARD = 3080474370  # murmur3("BlackBoard"): a CheckList entry's CheckType


def lift_client(source_members):
    """Ruto's Lift client (LIFT_CLIENT_SRC) with its in-pack `$parent` chain merged and its blackboard checks
    (LIFT_CHECK_BLACKBOARD: her AI's "IsLiftable", which no copy has) left out, or None when her pack lacks it or its
    ActionType is not Lift."""
    if LIFT_CLIENT_SRC not in source_members:
        return None
    param = _merged_chain(source_members, LIFT_CLIENT_SRC)
    if param.get("ActionType") != byml.UInt(LIFT_ACTION_TYPE):
        return None
    if "CheckList" in param:
        param["CheckList"] = [c for c in param["CheckList"]
                              if not (isinstance(c, dict) and
                                      getattr(c.get("CheckType"), "v", c.get("CheckType")) == LIFT_CHECK_BLACKBOARD)]
    return param


def lift_prompt_paths(actor):
    """The young copy's (attention sender param, Lift client param) member paths."""
    return (f"{ATTENTION_SENDER_DIR}{actor}{ATTENTION_SENDER_SUFFIX}",
            f"{ATTENTION_CLIENT_DIR}{actor}_Lift{ATTENTION_CLIENT_SUFFIX}")


def lift_prompt_files(actor, client, sender_doc=None):
    """{member path: (bytes, the member it is cut from)} of the young copy's lift prompt. `sender_doc`: the copy's
    own sender already made (the `_Pvp` copy's, add_pvp): the Lift client goes after its clients."""
    sender, path = lift_prompt_paths(actor)
    if sender_doc is None:
        doc, src = {"ClientList": []}, f"{ATTENTION_SENDER_DIR}NpcZoraRutoChild{ATTENTION_SENDER_SUFFIX}"
    else:
        doc, src = dict(sender_doc), f"{ATTENTION_SENDER_DIR}EnemyCommon{ATTENTION_SENDER_SUFFIX}"
    doc["ClientList"] = [*doc.get("ClientList", []), _work_ref(path)]
    return {path: (byml.dumps(client), LIFT_CLIENT_SRC), sender: (byml.dumps(doc), src)}


def add_lift_prompt(doc, actor, files, client):
    """Gives the young copy's ActorParam `doc` an attention sender with the Lift client (lift_prompt_files): its own
    new one, or (row 312) the Lift client added to the copy's own sender (the `_Pvp` copy's: the same path,
    lift_prompt_paths == attention_paths). A sender that is not the copy's own (one of the game's) is left as it is:
    None. Returns the files made, or None."""
    sender = lift_prompt_paths(actor)[0]
    ref = doc["Components"].get("AttentionSenderRef")
    if ref is not None and (ref_to_member(ref) != sender or sender not in files):
        return None
    own = lift_prompt_files(actor, client, byml.loads(files[sender]) if ref is not None else None)
    for path, (data, _) in own.items():
        files[path] = data
    doc["Components"]["AttentionSenderRef"] = "?" + sender
    return own


def add_carry(doc, actor, files):
    """The young puppet's carried pose (asb_carry): its own AnimationParam (the player's, Ruto's animations
    added, retargeted) and its ASRef on the carry AS root. Returns the AnimationParam's member path, or None
    when the player's AnimationParam is not in the pack (then the puppet is left as it was)."""
    src = ref_to_member(doc["Components"].get("AnimationRef"))
    if not src or src not in files:
        return None
    path = asb_carry.carry_animation_path(actor)
    files[path] = byml.dumps(asb_carry.carry_animation_param(byml.loads(files[src])))
    doc["Components"]["AnimationRef"] = "?" + path
    doc["Components"]["ASRef"] = "?" + asb_carry.CARRY_AS
    return path


def tunic_model_info(actor, variant, project):
    """(member path, bytes) of a colour puppet's ModelInfo: the player's model under its own
    project name, `Model/<project>.Player_<variant>.bfres` (puppet_pack.tunic)."""
    path = f"Component/ModelInfo/{actor}.engine__component__ModelInfo.bgyml"
    return path, byml.dumps({"FmdbName": f"Player_{variant}", "ModelProjectName": project})


def build_pack(members, variant, sound=True, player_footsteps=False, sound_user=None, actor=None,
               project=None, basic_xlink=False, perception=None, as_ref=None, body=False, liftable=None,
               carry=False, pvp=None, lift_prompt=None, cloth=True, cloth_path=None, effects=True, carry_seat=False):
    """Returns (pack bytes, actor param bytes, member list, equipment keys) for one variant.
    `actor`: the pack's actor (default CoopPuppet_<variant>); `project`: a model project of its own
    (a tunic colour), else the player's. `perception`: perception_members() to make the puppet a
    target of the game's perception (PERCEPTION_SOURCE), or None. `as_ref`: an AS root of its own
    (a skin's copy, skin.as_path), else the player's. `body`: the puppet's own body (`--puppet-body`,
    puppet_body). `liftable`: liftable_param() to make the puppet liftable (`--puppet-liftable`), or None;
    every variant in LIFTABLE_VARIANTS (young and adult, owner 2026-12-14) takes it. `carry`: with
    `liftable`, the young puppet plays Ruto's carried pose (asb_carry): its ASRef on asb_carry.CARRY_AS (unless
    a skin gives its own AS) and an AnimationParam of its own with Ruto's animations, retargeted.
    `pvp`: attention_clients() to make this actor a `_Pvp` copy (`--puppet-pvp`: a body with the `Tgt` sensor,
    add_pvp), or None. `cloth`: the puppet's own cloth Physics (add_cloth, row 313; a body has it already);
    `cloth_path`: a Character Select character's own cloth (character_cloth), else Link's."""
    player = f"Player_{variant}"
    actor = actor or puppet_name(variant)
    player_components = flatten_actor_param(members, player)
    doc = make_actor_param(player_components, sound, basic_xlink, effects)
    files = collect_members(members, doc)
    if perception:
        add_perception(doc, player_components, members, actor, files, perception)
    if body or pvp:
        add_body(doc, player_components, members, actor, files, sensors=bool(pvp), cloth_path=cloth_path)
    elif cloth:
        add_cloth(doc, player_components, members, actor, files, cloth_path)
    if pvp:
        add_pvp(doc, player_components, members, actor, files, pvp, variant)
    if liftable and variant in LIFTABLE_VARIANTS:
        add_liftable(doc, actor, files, liftable)
        if carry_seat:
            add_carry_seat(doc, actor, files)  # carry-fable S2: the seat our real Link rides (probe packs only)
        if lift_prompt is not None:
            add_lift_prompt(doc, actor, files, lift_prompt)
        if carry and variant in asb_carry.CARRY_VARIANTS and not as_ref:
            add_carry(doc, actor, files)
    if project:
        path, data = tunic_model_info(actor, variant, project)
        files[path] = data
        doc["Components"]["ModelInfoRef"] = "?" + path
    if as_ref:
        doc["Components"]["ASRef"] = "?" + as_ref
    keys = equipment_keys(files, doc)
    fs = puppet_footstep(doc, actor) if sound and not player_footsteps else None
    if fs:
        path, data, _ = fs
        files[path] = data  # its $parent, the player's file and that one's parent, stay in the pack
        doc["Components"]["SoundFootStepRef"] = "?" + path
    if sound and sound_user:
        path, data, _ = puppet_slink(doc, actor, sound_user)
        files[path] = data
        doc["Components"]["SLinkRef"] = "?" + path
    ap = byml.dumps(doc)
    files[actor_param_path(actor)] = ap
    return sarc.write(files), ap, sorted(files), keys


def make_stand_in_param(components, extra=()):
    """A stand-in's ActorParam: the shootable's model (and LOD, and the `extra` components it
    has) with the shared defaults."""
    if "ModelInfoRef" not in components:
        raise BuildError("the shootable's ActorParam has no ModelInfoRef")
    comps = {k: components[k] for k in STAND_IN_COMPONENTS + tuple(extra) if k in components}
    comps.update(FIXED_COMPONENTS)
    for k in extra:  # a kept component wins over the shared default (the shootable's own XLinkRef)
        if k in components:
            comps[k] = components[k]
    return {"Components": comps}


def ride_hit(members, components, name):
    """A RIDE_HIT stand-in's own hit files: {member path: (bytes, the member it is cut from)}: its PhysicsParam and
    ControllerSet (the source's target sensor chain only, RIDE_HIT_SENSORS) and its LifeParam (pvp_life). The
    source's merged ActorParam components `components`."""
    for key in ("SensorHitRef", "LifeRef"):
        if ref_to_member(components.get(key)) not in members:
            raise BuildError(f"{name}: its source's ActorParam has no {key} in the pack")
    src = ref_to_member(components.get("PhysicsRef"))
    if not src or src not in members:
        raise BuildError(f"{name}: its source's ActorParam has no PhysicsRef in the pack")
    cs_src = ref_to_member(_merged_chain(members, src).get("ControllerSetPath"))
    if not cs_src or cs_src not in members:
        raise BuildError(f"{name}: its source's physics param {src} has no ControllerSet in the pack")
    cs = _merged_chain(members, cs_src)
    own_cs = {k: cs[k] for k in RIDE_HIT_KEEP if k in cs}
    for key, names in RIDE_HIT_SENSORS.items():
        field = "AliasSensor" if key == "AliasSensorList" else "Name"
        keep = [e for e in cs.get(key) or () if isinstance(e, dict) and e.get(field) in names]
        if len(keep) != len(names):
            raise BuildError(f"{name}: the ControllerSet {cs_src} has no {'/'.join(names)} in {key}")
        own_cs[key] = keep
    shapes = set()
    for e in own_cs["RigidBodySensorNamePathAry"]:
        s_src = ref_to_member(e.get("FilePath"))
        if s_src not in members:
            raise BuildError(f"{name}: {e.get('FilePath')} is not in the pack")
        shapes.add(_merged_chain(members, s_src).get("ShapeName"))
    own_cs["ShapeNamePathAry"] = [e for e in cs.get("ShapeNamePathAry") or ()
                                  if isinstance(e, dict) and e.get("Name") in shapes]
    if len(own_cs["ShapeNamePathAry"]) != len(shapes):
        raise BuildError(f"{name}: the ControllerSet {cs_src} has no shape {'/'.join(sorted(map(str, shapes)))}")
    phys_path, cs_path = body_paths(name)[:2]
    own = {phys_path: (byml.dumps({"ControllerSetPath": _work_ref(cs_path)}), src),
           cs_path: (byml.dumps(own_cs), cs_src)}
    own.update(pvp_life(members, ref_to_member(components["LifeRef"]), name))
    return own


def build_stand_in(members, source, name, template=None, hit=None):
    """Returns (pack bytes, actor param bytes, member list) for one stand-in. With the impacts' AI
    `template`, a stand-in in STAND_IN_EFFECTS also gets its ELink user and an AI root that plays
    its effect key once. `hit`: a RIDE_HIT stand-in's own hit files (ride_hit), so it can be hit."""
    components = flatten_actor_param(members, source)
    doc = make_stand_in_param(components, STAND_IN_EXTRA_COMPONENTS.get(name, ()))
    files = collect_members(members, doc)
    if hit:
        for path, (data, _) in hit.items():
            files[path] = data
            files.update(collect_members(members, byml.loads(data)))
        files.update(collect_members(members, {"SensorHitRef": components["SensorHitRef"]}))
        doc["Components"]["PhysicsRef"] = "?" + body_paths(name)[0]
        doc["Components"]["SensorHitRef"] = components["SensorHitRef"]
        doc["Components"]["LifeRef"] = "?" + pvp_life_path(ref_to_member(components["LifeRef"]), name)
    effect = STAND_IN_EFFECTS.get(name) if template is not None else None
    if effect:
        extra, comps = effect_files(template, name, effect[0], None, effect[1])
        files.update(extra)
        doc["Components"].update(comps)
    sound_user = STAND_IN_SLINK_USER.get(name)
    if sound_user:  # its own SLink param in place of the shootable's
        path = slink_path(name)
        files[path] = byml.dumps({"UserName": sound_user})
        doc["Components"]["SLinkRef"] = "?" + path
    ap = byml.dumps(doc)
    files[actor_param_path(name)] = ap
    return sarc.write(files), ap, sorted(files)


def build_field_stand_in(members, source, name):
    """(pack bytes, actor param bytes, member list) of a cast field's stand-in (FIELD_STAND_INS): the field's
    ELink param and LOD with the shared defaults; nothing that acts."""
    components = flatten_actor_param(members, source)
    if "ELinkRef" not in components:
        raise BuildError(f"{source}'s ActorParam has no ELinkRef")
    comps = {k: components[k] for k in FIELD_COMPONENTS if k in components}
    comps.update(FIXED_COMPONENTS)
    doc = {"Components": comps}
    files = collect_members(members, doc)
    ap = byml.dumps(doc)
    files[actor_param_path(name)] = ap
    return sarc.write(files), ap, sorted(files)


def impact_files(template, name, elink_user, slink_user, key):
    """{member path: bytes} of one impact actor's pack (its ActorParam last)."""
    comps = dict(FIXED_COMPONENTS)
    comps.update(IMPACT_COMPONENTS)
    files, effect_comps = effect_files(template, name, elink_user, slink_user, key)
    comps.update(effect_comps)
    files[actor_param_path(name)] = byml.dumps({"Components": comps})
    return files


def effect_files(template, name, elink_user, slink_user, key):
    """({member path: bytes}, {component: ref}) that make actor `name` play xlink `key` once on
    its own ELink and/or SLink user: the user params, the AI root and the AIInfo."""
    files = {}
    comps = {}
    if elink_user:
        path = f"{ELINK_DIR}{name}{ELINK_SUFFIX}"
        files[path] = byml.dumps({"UserName": elink_user})
        comps["ELinkRef"] = "?" + path
    if slink_user:
        path = slink_path(name)
        files[path] = byml.dumps({"UserName": slink_user})
        comps["SLinkRef"] = "?" + path
    files[f"AI/{name}.root.ainb"] = ainb.oneshot_root(template, f"{name}.root", key,
                                                      elink=bool(elink_user), slink=bool(slink_user))
    info = f"AI/AIInfo/{name}.engine__actor__AIInfo.bgyml"
    files[info] = byml.dumps({"RootAIRef": f"Work/AI/Root/{name}.root.ain"})
    comps["AIInfoRef"] = "?" + info
    return files, comps


def effect_entry(table, path, data, source_members):
    """The size-table entry of an effect file (effect_files / impact_files: the trail stand-in's and the impacts' AI
    root, AIInfo, ELink / SLink params and the impacts' ActorParam), all new files of ours. The AI root: the
    template's entry and its bytes (as before). A param: the game's entry of the IMPACT_SOURCE file of the same kind
    (same folder and type: its AIInfo, ELinkParam, SLinkParam, ActorParam with its $parents), by chain_entry. The
    game parses a param in a heap of its entry, and its entries run ~5 KB over the file (ELinkParam 84 bytes: 5160;
    AIInfo 216: 5312). Sized as the file and 4 KB (forms-pick-342), CoopShotTrail_Seed was dropped on every create
    (23 'request dropped' in the lane logs, never made; CoopShotFx_Seed, the same less these files, was made), and
    so were the impacts (issue 198). With no such file in the source: the file and the margin."""
    if path.endswith(".ainb"):
        return max((table.get(IMPACT_TEMPLATE) or 0) + len(data), len(data) + PACK_SIZE_MARGIN)
    folder, _, base = path.rpartition("/")
    kind = base.split(".", 1)[1] if "." in base else base
    like = sorted(m for m in source_members
                  if m.rpartition("/")[0] == folder and m.endswith("." + kind) and table.get(m))
    if not like:
        return len(data) + PACK_SIZE_MARGIN
    return chain_entry(table, chain_paths(source_members, like[0]), data, source_members)


def impact_row(source_row, name, elink_user, slink_user):
    """An impact's ActorInfo row: the source's (heap, radii), less its model and name, with its
    own effect and sound users and the puppet's INFO_OVERRIDES."""
    row = {k: v for k, v in source_row.items() if k not in IMPACT_DROP_INFO}
    if isinstance(row.get("PreActorRenderInfoHeapSize"), int):
        row["PreActorRenderInfoHeapSize"] = 0  # nothing drawn (as the game's effect locators)
    if elink_user:
        row["ELinkUserName"] = elink_user
    if slink_user:
        row["SLinkUserName"] = slink_user
    row.update(INFO_OVERRIDES)
    row["__RowId"] = name
    return row


def stand_in_row(source_row, name, with_effect=False):
    """The stand-in's ActorInfo row: the shootable's, less its effect, sound and name fields, with
    the puppet's INFO_OVERRIDES (and its STAND_IN_EFFECTS ELink user when `with_effect`)."""
    # (issue 166: a STAND_IN_XLINK one keeps the shootable's effect and sound user names)
    drop = ("ActorName",) if name in STAND_IN_XLINK else STAND_IN_DROP_INFO
    row = {k: v for k, v in source_row.items() if k not in drop}
    if with_effect and name in STAND_IN_EFFECTS:
        row["ELinkUserName"] = STAND_IN_EFFECTS[name][0]
    if name in STAND_IN_SLINK_USER:
        row["SLinkUserName"] = STAND_IN_SLINK_USER[name]
    row.update(INFO_OVERRIDES)  # calculated wherever it is, as the puppet (a far shot)
    row["__RowId"] = name
    return row


def _num(v):
    return v.v if isinstance(v, byml._Num) else v


def info_row(player_row, actor, heap=None, sound=True, sound_user=None, effects=True):
    """The puppet's ActorInfo row: the player's, less its player-only fields. `heap`, when given,
    sets InstanceHeapSize (a test switch, `--heap`), keeping the field's BYML type."""
    drop = DROP_INFO_FIELDS + (() if sound else SOUND_INFO_FIELDS) + (() if effects else EFFECT_INFO_FIELDS)
    row = {k: v for k, v in player_row.items() if k not in drop}
    row.update(INFO_OVERRIDES)
    if sound and sound_user:
        row["SLinkUserName"] = sound_user
    if heap is not None:
        old = row.get("InstanceHeapSize")
        row["InstanceHeapSize"] = type(old)(int(heap)) if isinstance(old, byml._Num) else int(heap)
    row["__RowId"] = actor
    return row


def upsert_rows(rows, new_rows):
    """Puts rows into a table sorted by __RowId (bytes), replacing rows with the same id."""
    by_id = {r["__RowId"]: r for r in rows}
    for r in new_rows:
        by_id[r["__RowId"]] = r
    return [by_id[k] for k in sorted(by_id, key=lambda s: s.encode("utf-8"))]


def tool_hash(folder=None):
    """One SHA-256 for the tool's own *.py and *.json files (this folder, not tests/; the *.json is
    voice_table.json, row 489), so the kit can tell a pack made by another version of the tool or its
    data (play.ps1, Get-PuppetPackHint, lanes.py and build.sh's pack_stamp take the same files):
    sha256 over "<name>:<sha256 of the file's bytes>\\n" for each file, names in ordinal order."""
    folder = folder or os.path.dirname(os.path.abspath(__file__))
    names = sorted((n for n in os.listdir(folder) if n.lower().endswith((".py", ".json"))
                    and os.path.isfile(os.path.join(folder, n))), key=lambda n: n.encode("utf-8"))
    text = "".join(f"{n}:{hashlib.sha256(read(os.path.join(folder, n))).hexdigest()}\n" for n in names)
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def find_one(romfs, pattern):
    hits = sorted(glob.glob(os.path.join(romfs, pattern)))
    if len(hits) != 1:
        raise BuildError(f"expected one file for {pattern} in {romfs}, found {len(hits)}")
    return hits[0]


def rel(romfs, path):
    return os.path.relpath(path, romfs).replace("\\", "/")


def strip_zs(path):
    return path[:-3] if path.endswith(".zs") else path


def nup_scene_files(n):
    """RomFS paths of the scene files (Banc/<scene>/*.bcett.byml.zs) in an open Nup, the ones
    dungeon_rooms.scene_rooms reads from a RomFS folder, and the two map files map_captures reads."""
    out = []
    for scene, (kind, _i) in sorted(n.listdir("Banc").items()):
        if kind == "d":
            out += n.glob(f"Banc/{scene}/*.bcett.byml.zs")
    for pattern in map_captures.FILES:  # the map pictures' places, for coop_maps.txt
        out += ui_pack.newest(n.glob(pattern)) if pattern == title_menu.SCREEN_GLOB else n.glob(pattern)[:1]
    return out


def nup_scene_npc_files(n, romfs, dicts):
    """RomFS paths of the Npc_ packs the scenes place (scene_npcs, read from `romfs`: a folder that already holds
    nup_scene_files), in an open Nup: guard_scenes opens them. A .nup build extracted none of them, so a kit pack's
    quiet_scenes was empty and puppets kept their perception in the stealth guards' scenes (review-0140-a, since 0.12.0)."""
    out = []
    for name in sorted(set().union(*scene_npcs(romfs, dicts).values())):
        out += n.glob(scene_npc_pack(name))[:1]
    return out


def extract_nup(n, out_dir, menus=False):
    """Write the files a build reads from an open Nup under out_dir (a RomFS folder): the pack's sources
    (dumpcheck.nup_files), the scene files, the menus' files (menus: --title-rows / --pause-tab), then what needs
    the dictionaries just taken out: the gear colours' sources, the scenes' Npc_ packs and the fonts talk_marks reads. Returns the paths.
    tests/test_puppet_pack.py NupParityTest checks that a folder build opens no RomFS file this leaves out."""
    rels = list(dumpcheck.nup_files(n).values()) + nup_scene_files(n) + (nup_menu_files(n) if menus else [])
    for rel in rels:
        nup.write_under(out_dir, rel, n.read(rel))
    dicts = zs.Dicts.from_romfs(out_dir)
    more = []
    for rel in nup_look_files(n, dicts) + nup_scene_npc_files(n, out_dir, dicts) + talk_marks.nup_files(n, dicts):
        if rel not in rels and rel not in more:
            more.append(rel)
            nup.write_under(out_dir, rel, n.read(rel))
    return rels + more


def nup_menu_files(n):
    """RomFS paths of what the menus' steps edit (title_menu.py's title rows, pause_menu.py's Multiplayer tab), in an
    open Nup: their UI archives and every language's message archive. A .nup build extracts only what is named, and
    these are not the pack's own sources: without them both steps were left out ("No such file")."""
    out = []
    for pattern in (title_menu.TITLE_ARCHIVE, pause_menu.COMMON_ARCHIVE, title_menu.SCREEN_GLOB):
        out += n.glob(pattern)[:1]
    newest = {}   # (a .nup has the base game's and the update's: the game reads the newest, Product.110 over 100)
    for rel in n.glob(pause_menu.MALS_GLOB):
        lang = rel.split("/")[-1].split(".")[0]
        if lang not in newest or _product(rel) > _product(newest[lang]):
            newest[lang] = rel
    out += [newest[lang] for lang in sorted(newest)]
    for rel in charsel_ui.sources() + coop_menu.sources() + coop_talk.sources() + coop_chat.sources() + form_swap_ui.sources():   # (the Characters tab's and co-op's screens' files)
        if rel not in out and n.glob(rel):
            out.append(rel)
    return out


def _product(rel):
    """The number after .Product. in a RomFS name (100, 110 ...), 0 when there is none."""
    part = rel.split(".Product.")[-1].split(".")[0] if ".Product." in rel else ""
    return int(part) if part.isdigit() else 0


def nup_look_files(n, dicts):
    """RomFS paths of the gear colours' sources in an open Nup: each gear texture (look_live.GEAR,
    for coop_look/gear.bin: your own sword, shields, gauntlets, boots) and each coloured item's
    actor pack and models (look_items.ITEMS, write_look_items: the puppets' copies). `dicts`: the
    game's zstd dictionaries (to read the item packs' ModelInfo). The 0.11.0 kit's packs, made
    from the player's .nup, had none of them: only the boots in gear.bin, and no item copies."""
    out = []
    for g in look_live.GEAR:
        out += n.glob(f"Tex/{g}.bntx.zs")[:1]
    for item in look_items.ITEMS:
        packs = n.glob(f"Pack/Actor/{item}.pack.zs")[:1]
        if not packs:
            continue
        out += packs
        try:
            _, project, _ = look_items.model_info(sarc.read(dicts.decompress(n.read(packs[0]))), item)
        except (look_items.TunicError, ValueError, KeyError):
            continue   # (write_look_items says so)
        out += n.glob(f"Model/{project}.*.bfres.zs")
    # The cap trims' models (look_cap.CAP: the Goron and Zora tunics'), read by name (look_cap.model_path), not
    # through a pack's ModelInfo; the player models are dumpcheck's already.
    for _tex, model in look_cap.CAP:
        rel = look_cap.model_path(model)
        if rel not in out and rel not in dumpcheck.OPTIONAL:
            out += n.glob(rel)
    return out


def read(path):
    with open(longpath.os_path(path), "rb") as f:
        return f.read()


def write(path, data):
    """Writes `path` (through `path`.tmp) at any folder depth: longpath.os_path (player row 437, a .tmp at 261)."""
    os.makedirs(longpath.os_path(os.path.dirname(path)), exist_ok=True)
    tmp = longpath.os_path(path + ".tmp")
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, longpath.os_path(path))


def recompress(dicts, original_raw, data, level=16):
    """Compresses like the game's own copy of the file: same dictionary, or none."""
    did = zs.frame_dict_id(original_raw)
    name = None
    if did:
        name = next((n for n, d in dicts.by_name.items() if d.dict_id() == did), None)
        if name is None:
            raise BuildError(f"no dictionary with id {did}")
    return dicts.compress(data, name, level=level)


# The variants whose own Link wears the colour's model copy (above). The child too since
# colour-agree: the owner's lane1 run (2026-11-14) showed the child's own Link with the hat in the
# colour but the body and sleeves still the game's green, its replaced Tex/ files in place, while
# the puppet of the same colour (renamed copies) was coloured all over: as the adult in bigrun5.
SELF_MODEL_VARIANTS = ("Adult", "Child")


def write_tunics(romfs, out_romfs, dicts, table, colors, log=print, self_dir=None, self_tiles=None,
                 self_dark_tiles=None, self_files=None, look_dir=None, look_files=None):
    """The recoloured tiles and the model copies that name them (puppet_pack.tunic), with their
    size-table entries (the game's own file's). Returns {colour: [paths]}. With `self_dir`, also
    the game's tile recoloured under its own name per colour (not green) into it, listed in
    `self_tiles` ({colour: file name}): your own Link in your colour; and the dark tile (the child's
    tunic body, tunic.DARK) the same way in `self_dark_tiles`. With `look_dir`, also each colour's
    texels of your own Link's tunic textures (puppet_pack.look_live), green among them, listed in
    `look_files` ({colour: file name}): your colour changed while the game runs."""
    if look_files is None:
        look_files = {}
    if self_dark_tiles is None:
        self_dark_tiles = {}
    if self_files is None:
        self_files = {}  # {colour: {romfs path: file beside the pack}}: every file of your own colour
    out = {}
    tile_rel = f"Tex/{tunic.TILE}.bntx.zs"
    tile_src = os.path.join(romfs, tile_rel)
    need = [tile_rel] + [f"Model/Player_{v}.Player_{v}.bfres.zs" for v in VARIANTS]
    missing = [p for p in need if not os.path.isfile(os.path.join(romfs, p))]
    if missing:
        log(f"tunics: no {', '.join(missing)} in this romfs, no colours")
        return out
    tile_raw = read(tile_src)
    tile = dicts.decompress(tile_raw)
    # The child model's second tunic texture (puppet_pack.tunic DARK): without it the child's
    # tunic body stays green. A romfs without it: the dark name stays the game's in the models.
    dark_rel = f"Tex/{tunic.DARK}.bntx.zs"
    dark_raw = dark = None
    if os.path.isfile(os.path.join(romfs, dark_rel)):
        dark_raw = read(os.path.join(romfs, dark_rel))
        dark = dicts.decompress(dark_raw)
    else:
        log(f"tunics: no {dark_rel} in this romfs, the child's tunic body stays green")
    tile_size = table.get(strip_zs(tile_rel))
    dark_size = table.get(strip_zs(dark_rel))
    # The other tunic textures, adult and child (puppet_pack.tunic_extra): only their green parts change.
    extras = {}
    for name in tunic_extra.EXTRA:
        rel_ = f"Tex/{name}.bntx.zs"
        if os.path.isfile(os.path.join(romfs, rel_)):
            raw_ = read(os.path.join(romfs, rel_))
            extras[name] = (rel_, raw_, dicts.decompress(raw_))
        else:
            log(f"tunics: no {rel_} in this romfs, that part of the tunic stays green")
    base = tunic.average_luma(tile)
    models = {}
    for v in VARIANTS:
        m_rel = f"Model/Player_{v}.Player_{v}.bfres.zs"
        m_src = os.path.join(romfs, m_rel)
        models[v] = (m_rel, read(m_src))
    # The boots in the body models (look_items.BODY_BOOTS): each colour's model names its own copy.
    boots = {}
    for name in look_items.BODY_BOOTS:
        b_rel = f"Tex/{name}.bntx.zs"
        if os.path.isfile(os.path.join(romfs, b_rel)):
            boots[name] = (b_rel, read(os.path.join(romfs, b_rel)))
        else:
            log(f"tunics: no {b_rel} in this romfs, those boots stay the game's on puppets")
    own_sizes = {}  # your own copies' Tex/ paths -> size-table entry, added once
    for c in colors:
        paths = []
        name = tunic.tile_name(c)
        # Your own Link's S copies for this colour, green too (npc-colour): the game's tunic
        # textures are shared with Mido's and Saria's models, so your own Link never wears them.
        own_set = bool(self_dir)
        try:
            # The puppets' copy is marked: its texels are never your own Link's (tunic.TUNIC_MARK).
            data = look_live.mark_bntx(tunic.tile_for(tile, c), tunic.TUNIC_MARK)
            # Your own Link's: marked (tunic.SELF_MARK), so never the texels of a texture the game shares
            # with other models (green: the game's own tile).
            own = (look_live.mark_bntx(tile if c == "green" else tunic.self_tile(tile, c), tunic.SELF_MARK)
                   if self_dir or look_dir else None)
        except tunic.TunicError as e:
            raise BuildError(f"{tile_rel}: {e}")
        look = [(tunic.TILE, tile if own is None else own)]
        # (0.11.9, exact puppet tunics: the puppets' copy as the pack writes it, to be found in memory and repainted
        # live in its wearer's exact colour; the same textures, in the same order, as green.bin's)
        pup = [(name, data)]
        if own is not None and self_dir and c != "green":
            # Same size as the game's tile once unpacked: its size-table entry stands. (Packs
            # before colour-agree put this one over the game's tile; the kit now uses self_files.)
            fname = f"{c}.bntx.zs"
            write(os.path.join(self_dir, fname), recompress(dicts, tile_raw, own))
            self_tiles[c] = f"{tunic.SELF_DIR}/{fname}"
        if own_set:
            own_name = tunic.tile_name(c, tunic.SELF_LETTER)
            fname = f"{c}.{own_name}.bntx.zs"
            write(os.path.join(self_dir, fname), recompress(dicts, tile_raw, tunic.rename(own, tunic.TILE, own_name)))
            self_files.setdefault(c, {})[f"Tex/{own_name}.bntx.zs"] = f"{tunic.SELF_DIR}/{fname}"
            own_sizes[strip_zs(f"Tex/{own_name}.bntx.zs")] = tile_size or len(own) + PACK_SIZE_MARGIN
        dst = f"Tex/{name}.bntx.zs"
        write(os.path.join(out_romfs, dst), recompress(dicts, tile_raw, data))
        table.add_new(strip_zs(dst), tile_size or len(data) + PACK_SIZE_MARGIN)
        paths.append(dst)
        if dark is not None:
            try:
                ddata = look_live.mark_bntx(tunic.dark_tile_for(tile, dark, c), tunic.TUNIC_MARK)
                own_dark = (look_live.mark_bntx(dark if c == "green" else tunic.self_dark_tile(tile, dark, c),
                                                tunic.SELF_MARK) if self_dir or c == "green" else None)
            except tunic.TunicError as e:
                raise BuildError(f"{dark_rel}: {e}")
            # Green is the game's dark tile (its size); the rest are BC3 like the main tile.
            size = dark_size if c == "green" else tile_size
            if own_dark is not None and self_dir:
                if c != "green":
                    fname = f"{c}.dark.bntx.zs"
                    write(os.path.join(self_dir, fname), recompress(dicts, tile_raw, own_dark))
                    self_dark_tiles[c] = f"{tunic.SELF_DIR}/{fname}"
                own_name = tunic.dark_name(c, tunic.SELF_LETTER)
                fname = f"{c}.{own_name}.bntx.zs"
                write(os.path.join(self_dir, fname),
                      recompress(dicts, dark_raw if c == "green" else tile_raw,
                                 tunic.rename(own_dark, tunic.DARK, own_name)))
                self_files.setdefault(c, {})[f"Tex/{own_name}.bntx.zs"] = f"{tunic.SELF_DIR}/{fname}"
                # (one entry for every colour's file: the biggest of them)
                own_rel = strip_zs(f"Tex/{own_name}.bntx.zs")
                own_sizes[own_rel] = max(own_sizes.get(own_rel, 0), (size or len(own_dark) + PACK_SIZE_MARGIN)
                                         if c == "green" else tile_size or len(own_dark) + PACK_SIZE_MARGIN)
            pup.append((tunic.dark_name(c), ddata))
            if look_dir:
                # In memory: the game's ASTC dark tile (green), else the BC3 copy your own Link
                # wears for that colour; without those, the ASTC one recoloured in place.
                try:
                    look.append((tunic.DARK, own_dark if own_dark is not None
                                 else tunic_extra.recolor(dark, c, base)))
                except tunic.TunicError as e:
                    raise BuildError(f"{dark_rel}: {e}")
            ddst = f"Tex/{tunic.dark_name(c)}.bntx.zs"
            write(os.path.join(out_romfs, ddst),
                  recompress(dicts, dark_raw if c == "green" else tile_raw, ddata))
            table.add_new(strip_zs(ddst), size or len(ddata) + PACK_SIZE_MARGIN)
            paths.append(ddst)
        for name, (e_rel, e_raw, e_data) in extras.items():
            try:
                e_own = None if c == "green" else tunic_extra.recolor(e_data, c, base)
                e_pup = look_live.mark_bntx(tunic_extra.for_puppet(e_data, e_own, name, c), tunic.TUNIC_MARK)
                # your own Link's: marked (an extra with no green part is the game's own texels)
                e_own = look_live.mark_bntx(e_data if e_own is None else e_own, tunic.SELF_MARK)
            except tunic.TunicError as e:
                raise BuildError(f"{e_rel}: {e}")
            look.append((name, e_own))
            pup.append((tunic_extra.extra_name(name, c), e_pup))
            if own_set:
                # Same size and layout as the game's file.
                own_name = tunic_extra.extra_name(name, c, tunic.SELF_LETTER)
                fname = f"{c}.{own_name}.bntx.zs"
                write(os.path.join(self_dir, fname), recompress(dicts, e_raw, tunic.rename(e_own, name, own_name)))
                self_files.setdefault(c, {})[f"Tex/{own_name}.bntx.zs"] = f"{tunic.SELF_DIR}/{fname}"
                own_sizes[strip_zs(f"Tex/{own_name}.bntx.zs")] = (table.get(strip_zs(e_rel))
                                                                  or len(e_own) + PACK_SIZE_MARGIN)
            edst = f"Tex/{tunic_extra.extra_name(name, c)}.bntx.zs"
            write(os.path.join(out_romfs, edst), recompress(dicts, e_raw, e_pup))
            table.add_new(strip_zs(edst), table.get(strip_zs(e_rel)) or len(e_pup) + PACK_SIZE_MARGIN)
            paths.append(edst)
        for v, (m_rel, m_raw) in models.items():
            names = [n for n in extras if v in tunic_extra.EXTRA[n]]
            try:
                m_data = dicts.decompress(m_raw)
                data = tunic.model_for(m_data, c, dark=dark is not None)
                data = tunic_extra.model_names(data, c, names)
                data = look_items.body_model_for(data, c, tuple(boots)) if boots else data   # (the puppets' only)
                own_model = None
                if own_set and v in SELF_MODEL_VARIANTS:
                    own_model = tunic.model_for(m_data, c, dark=dark is not None, letter=tunic.SELF_LETTER)
                    own_model = tunic_extra.model_names(own_model, c, names, letter=tunic.SELF_LETTER)
            except tunic.TunicError as e:
                raise BuildError(f"{m_rel}: {e}")
            dst = f"Model/{tunic.project_name(v, c)}.Player_{v}.bfres.zs"
            write(os.path.join(out_romfs, dst), recompress(dicts, m_raw, data, level=3))
            table.add_new(strip_zs(dst), table.get(strip_zs(m_rel)) or len(data) + PACK_SIZE_MARGIN)
            paths.append(dst)
            if own_model is not None:
                # Your own Link wears its own model copy (same size: the game's entry stands),
                # naming your own S textures: bigrun5 (adult) and the lane1 run of 2026-11-14
                # (child) showed the game's own names replaced in Tex/ did not reach the whole
                # tunic, while renamed ones did; and not the puppets' copies (colour-agree).
                fname = f"{c}.Player_{v}.bfres.zs"
                write(os.path.join(self_dir, fname), recompress(dicts, m_raw, own_model, level=3))
                self_files.setdefault(c, {})[m_rel] = f"{tunic.SELF_DIR}/{fname}"
        for name, (b_rel, b_raw) in boots.items():
            try:
                b_data = look_items.boots_texture_for(dicts.decompress(b_raw), name, c)
            except tunic.TunicError as e:
                raise BuildError(f"{b_rel}: {e}")
            b_dst = f"Tex/{look_items.boots_name(name, c)}.bntx.zs"
            write(os.path.join(out_romfs, b_dst), recompress(dicts, b_raw, b_data))
            table.add_new(strip_zs(b_dst), table.get(strip_zs(b_rel)) or len(b_data) + PACK_SIZE_MARGIN)
            paths.append(b_dst)
            if name == look_items.HAIR:
                # hair-link: the child's model names a hair copy of its own (look_items.child_hair_name).
                try:
                    h_data = look_items.child_hair_texture_for(dicts.decompress(b_raw), c)
                except tunic.TunicError as e:
                    raise BuildError(f"{b_rel}: {e}")
                h_dst = f"Tex/{look_items.child_hair_name(c)}.bntx.zs"
                write(os.path.join(out_romfs, h_dst), recompress(dicts, b_raw, h_data))
                table.add_new(strip_zs(h_dst), table.get(strip_zs(b_rel)) or len(h_data) + PACK_SIZE_MARGIN)
                paths.append(h_dst)
        if look_dir:
            write(os.path.join(look_dir, f"{c}.bin"), look_live.pack(look))
            look_files[c] = f"{look_live.DIR}/{c}.bin"
            if c != "green":   # (the plain puppet's tunic is the game's own: never repainted)
                write(os.path.join(look_dir, f"puppet-{c}.bin"), look_live.pack(pup))
                look_files[f"puppet-{c}"] = f"{look_live.DIR}/puppet-{c}.bin"
        out[c] = paths
        log(f"tunic {c}: {tunic.tile_name(c)} and {len(models)} models")
    if look_dir and out and "green" not in out:
        # Green to go back to: the game's own texels, marked as green's S copies would be
        # (tunic.SELF_MARK), never the game's shared ones: with no green S copies in the pack your
        # own Link is not found (keeps its colour) rather than every Kokiri repainted (npc-colour).
        mark = lambda b: look_live.mark_bntx(b, tunic.SELF_MARK)  # noqa: E731
        look = [(tunic.TILE, mark(tile))] + ([(tunic.DARK, mark(dark))] if dark is not None else [])
        look += [(n, mark(e_data)) for n, (_, _, e_data) in extras.items()]
        write(os.path.join(look_dir, "green.bin"), look_live.pack(look))
        look_files["green"] = f"{look_live.DIR}/green.bin"
    for path, size in own_sizes.items():
        table.add_new(path, size)
    if self_dark_tiles and dark is not None:
        # The kit puts a BC3 copy (the main tile's size) over the game's ASTC dark tile: its
        # entry must hold the bigger of the two. A bigger entry is fine for the game's own file.
        need = tile_size or len(tile) + PACK_SIZE_MARGIN
        if dark_size is None or dark_size < need:
            table.set(strip_zs(dark_rel), need)
    return out


def twin_fmdb(project, model_file):
    """The FmdbName of `Model/<project>.<fmdb>.bfres.zs`."""
    return model_file[len(project) + 1:-len(".bfres.zs")]


def in_project_models(dicts, romfs, members, item, project, models, tag, say):
    """Row 320: the model files a twin of `item` copies into its own project (look_items.own_fmdbs), or [] when it
    gets no twins: its AnimationParam names no resources, or a model is missing or cannot take a copy's name (said)."""
    try:
        if not look_items.keeps_project(members, item):
            return []
        fmdbs = look_items.own_fmdbs(members, item)
        out = [m for m in models if twin_fmdb(project, m) in fmdbs]
        if len(out) != len(fmdbs):
            raise look_items.TunicError(f"not every model ({', '.join(fmdbs)}) in Model/{project}.*")
        for m in out:
            look_items.model_in_project(dicts.decompress(read(os.path.join(romfs, "Model", m))), project,
                                        twin_fmdb(project, m), tag)
        return out
    except (look_items.TunicError, ValueError, KeyError) as e:
        say(e)
        return []


def write_look_items(romfs, out_romfs, dicts, table, ai_rows, gai_rows, copies, log=print):
    """The puppets' own copies of the coloured items (puppet_pack.look_items): per copy, each
    item's actor, its models naming the slot's textures, and those textures. Returns (the
    manifest's look_items, new ActorInfo rows, new GameActorInfo rows); an item this romfs lacks
    is left out and said."""
    made, new_ai, new_gai, files, twins = [], [], [], [], []
    textures = {}  # gear name -> (Tex/ path, raw), read once
    for item in look_items.ITEMS:
        src = os.path.join(romfs, "Pack", "Actor", f"{item}.pack.zs")
        if not os.path.isfile(src) or item not in ai_rows:
            log(f"look items: no {item} in this romfs, its colours stay the game's on puppets")
            continue
        try:
            members = sarc.read(dicts.decompress(read(src)))
            _, project, _ = look_items.model_info(members, item)
            info_chain = look_items.model_info_chain(members, item)
        except (look_items.TunicError, ValueError, KeyError) as e:
            log(f"look items: {item} left out ({e})")
            continue
        models = sorted(f for f in os.listdir(os.path.join(romfs, "Model"))
                        if f.startswith(project + ".") and f.endswith(".bfres.zs"))
        if not models:
            log(f"look items: no Model/{project}.* in this romfs, {item} left out")
            continue
        # Row 320: an item whose clips the game plays also gets twins in its own model project (look_items.twin_name);
        # a twin it cannot make is said, and its 0.12.0 copies are made all the same.
        twin_models = in_project_models(dicts, romfs, members, item, project, models, look_items.look_tag(1),
                                        lambda e: log(f"look items: {item}: no twins ({e}), its copies as before"))
        # (the pool's copies, then one more, the neutral copy (row 198): the game's colours, marked, never
        # painted, worn by a puppet with no copy of its own, so it never wears the game's item your colour is drawn on)
        for slot in range(1, copies + 2):
            plain = look_items.actor_name(item, slot)
            kinds = [(plain, None, models)]
            if twin_models:
                kinds.append((look_items.twin_name(plain), look_items.look_tag(slot), twin_models))
            named = set()
            paths = []
            for actor, tag, copy_models in kinds:
                pack, ap, info = look_items.copy_pack_as(members, item, actor, tag=tag)
                dst = f"Pack/Actor/{actor}.pack.zs"
                write(os.path.join(out_romfs, dst), dicts.compress(pack, PACK_DICT))
                table.add_new(strip_zs(dst), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
                # Sized as the item's own files and room for what the copy's names add (chain_entry with the
                # members: grown_room). Without it a copy's ModelInfo (the item's, its project renamed '<item>_LookN',
                # 16 bytes longer) had the item's entry alone: 5320 for Weapon_Sword_Master_Look8, below the 5336 the
                # game gives the smallest ModelInfo of that size (pack-size-guard, size_guard.py's kind floor).
                table.add_new(look_items.actor_param_path(actor),
                              chain_entry(table, [look_items.actor_param_path(item)], ap, members))
                table.add_new(look_items.model_info_path(actor), chain_entry(table, info_chain, info, members))
                # Row 184: the copy's own AnimationParam (retargeted clips), with room for each IsRetarget it adds
                # (row 198: sized as the item's, the game refused to make the shield copies).
                anim = look_items.copy_animation_param(members, item, actor) if tag is None else None
                if anim is not None:
                    anim_size = table.get(look_items.item_animation_param(members, item)[0]) or 0
                    table.add_new(anim[0], look_items.copy_animation_param_entry(members, item, anim_size, anim[1],
                                                                                 PACK_SIZE_MARGIN))
                if tag is None:
                    new_ai.append(look_items.info_row(ai_rows[item], item, slot))
                else:
                    new_ai.append(look_items.info_row_as(ai_rows[item], actor,
                                                         fmdb=look_items.copy_fmdb(twin_fmdb(project, copy_models[0]), tag)))
                new_gai.append(dict(gai_rows.get(item, {}), __RowId=actor))
                paths.append(dst)
                for m in copy_models:
                    m_rel = f"Model/{m}"
                    m_raw = read(os.path.join(romfs, "Model", m))
                    data, names = look_items.model_for(dicts.decompress(m_raw), slot)
                    named.update(names)
                    m_dst = f"Model/{actor}{m[len(project):]}"
                    if tag is not None:
                        fm = twin_fmdb(project, m)
                        data = look_items.model_in_project(data, project, fm, tag)
                        m_dst = f"Model/{project}.{look_items.copy_fmdb(fm, tag)}.bfres.zs"
                    write(os.path.join(out_romfs, m_dst), recompress(dicts, m_raw, data, level=3))
                    table.add_new(strip_zs(m_dst), table.get(strip_zs(m_rel)) or len(data) + PACK_SIZE_MARGIN)
                    paths.append(m_dst)
            for g in sorted(named):
                if g not in textures:
                    t_rel = f"Tex/{g}.bntx.zs"
                    p = os.path.join(romfs, t_rel)
                    textures[g] = (t_rel, read(p)) if os.path.isfile(p) else None
                if textures[g] is None:
                    continue
                t_rel, t_raw = textures[g]
                data = look_items.texture_for(dicts.decompress(t_raw), g, slot)
                t_dst = f"Tex/{look_items.tex_name(g, slot)}.bntx.zs"
                write(os.path.join(out_romfs, t_dst), recompress(dicts, t_raw, data))
                table.add_new(strip_zs(t_dst), table.get(strip_zs(t_rel)) or len(data) + PACK_SIZE_MARGIN)
                paths.append(t_dst)
            files += paths
        if twin_models:
            twins.append(item)
        made.append(item)
    if made:
        log(f"look items: {len(made)} items x {copies} copies + the neutral one ({len(files)} files): "
            "puppets in their own gear colours")
    return ({"copies": copies, "neutral": copies + 1, "actors": made, "twins": twins, "files": files}
            if made else None, new_ai, new_gai)


def write_blade_items(romfs, out_romfs, dicts, table, ai_rows, gai_rows, copies, log=print):
    """Wearer copies (look_items, "Wearer copies"): every player item whose weapon component
    sets its model's values from its wearer, read from the romfs (look_items.is_wearer_item), once
    per player number; its models once per model project and number, the game's bytes unchanged.
    Returns (the manifest's blade_items, new ActorInfo rows, new GameActorInfo rows)."""
    made, new_ai, new_gai, files, twins = [], [], [], [], []
    pdir = os.path.join(romfs, "Pack", "Actor")
    mdir = os.path.join(romfs, "Model")
    model_files = sorted(f for f in os.listdir(mdir) if f.endswith(".bfres.zs")) if os.path.isdir(mdir) else []
    projects_done = set()
    for f in sorted(os.listdir(pdir)) if os.path.isdir(pdir) else []:
        if not f.startswith("Weapon_") or not f.endswith(".pack.zs"):
            continue
        item = f[:-len(".pack.zs")]
        try:
            members = sarc.read(dicts.decompress(read(os.path.join(pdir, f))))
            if not look_items.is_wearer_item(members, item):
                continue
            _, project, _ = look_items.model_info(members, item)
            info_chain = look_items.model_info_chain(members, item)
        except (look_items.TunicError, ValueError, KeyError) as e:
            log(f"wearer copies: {item} left out ({e})")
            continue
        if item not in ai_rows:
            log(f"wearer copies: {item} has no ActorInfo row, left out")
            continue
        models = [m for m in model_files if m.startswith(project + ".")]
        if not models:
            log(f"wearer copies: no Model/{project}.* in this romfs, {item} left out")
            continue
        # Row 320: twins in the item's own model project, as in write_look_items.
        twin_models = in_project_models(dicts, romfs, members, item, project, models,
                                        look_items.blade_tag(1),
                                        lambda e: log(f"wearer copies: {item}: no twins ({e}), its copies as before"))
        for n in range(1, copies + 1):
            plain_actor = look_items.blade_name(item, n)
            copy_project = look_items.blade_name(project, n)
            kinds = [(plain_actor, None, models)]
            if twin_models:
                kinds.append((look_items.twin_name(plain_actor), look_items.blade_tag(n), twin_models))
            for actor, tag, copy_models in kinds:
                pack, ap, info = look_items.copy_pack_as(members, item, actor, copy_project, tag=tag)
                dst = f"Pack/Actor/{actor}.pack.zs"
                write(os.path.join(out_romfs, dst), dicts.compress(pack, PACK_DICT))
                table.add_new(strip_zs(dst), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
                # Sized as the item's own files and room for what the copy's names add (chain_entry with the
                # members: grown_room). Without it a copy's ModelInfo (the item's, its project renamed '<item>_LookN',
                # 16 bytes longer) had the item's entry alone: 5320 for Weapon_Sword_Master_Look8, below the 5336 the
                # game gives the smallest ModelInfo of that size (pack-size-guard, size_guard.py's kind floor).
                table.add_new(look_items.actor_param_path(actor),
                              chain_entry(table, [look_items.actor_param_path(item)], ap, members))
                table.add_new(look_items.model_info_path(actor), chain_entry(table, info_chain, info, members))
                # Row 184: the copy's own AnimationParam (retargeted clips), with room for each IsRetarget it adds
                # (row 198: sized as the item's, the game refused to make the shield copies).
                anim = look_items.copy_animation_param(members, item, actor) if tag is None else None
                if anim is not None:
                    anim_size = table.get(look_items.item_animation_param(members, item)[0]) or 0
                    table.add_new(anim[0], look_items.copy_animation_param_entry(members, item, anim_size, anim[1],
                                                                                 PACK_SIZE_MARGIN))
                if tag is None:
                    new_ai.append(look_items.info_row_as(ai_rows[item], actor, copy_project))
                else:
                    new_ai.append(look_items.info_row_as(ai_rows[item], actor,
                                                         fmdb=look_items.copy_fmdb(twin_fmdb(project, copy_models[0]), tag)))
                new_gai.append(dict(gai_rows.get(item, {}), __RowId=actor))
                files.append(dst)
                key = (project, n) if tag is None else (project, n, tuple(copy_models))
                if key in projects_done:
                    continue   # (the Giant's Knife on the Biggoron's, a bottle on Item_Bottle's: its models are there already)
                projects_done.add(key)
                named = set()
                for m in copy_models:
                    raw = read(os.path.join(mdir, m))
                    m_dst = f"Model/{copy_project}{m[len(project):]}"
                    # (row 198: its own gear textures, marked, never the game's that your Link's colour is drawn over)
                    data, names = look_items.blade_model_for(dicts.decompress(raw), n)
                    if tag is not None:
                        fm = twin_fmdb(project, m)
                        data = look_items.model_in_project(data, project, fm, tag)
                        m_dst = f"Model/{project}.{look_items.copy_fmdb(fm, tag)}.bfres.zs"
                    named.update(names)
                    write(os.path.join(out_romfs, m_dst),
                          recompress(dicts, raw, data, level=3) if names or tag is not None else raw)
                    table.add_new(strip_zs(m_dst), table.get(strip_zs(f"Model/{m}")) or len(data))
                    files.append(m_dst)
                for g in sorted(named):
                    t_dst = f"Tex/{look_items.blade_tex_name(g, n)}.bntx.zs"
                    if t_dst in files:
                        continue   # (the plain copy's and its twin's: one texture)
                    t_rel = f"Tex/{g}.bntx.zs"
                    t_path = os.path.join(romfs, t_rel)
                    if not os.path.isfile(t_path):
                        continue
                    t_raw = read(t_path)
                    t_data = look_items.blade_texture_for(dicts.decompress(t_raw), g, n)
                    write(os.path.join(out_romfs, t_dst), recompress(dicts, t_raw, t_data))
                    table.add_new(strip_zs(t_dst), table.get(strip_zs(t_rel)) or len(t_data) + PACK_SIZE_MARGIN)
                    files.append(t_dst)
        if twin_models:
            twins.append(item)
        made.append(item)
    if made:
        log(f"wearer copies: {len(made)} items ({', '.join(made)}) x {copies} player numbers, "
            f"{len({k[0] for k in projects_done if len(k) == 2})} model projects ({len(files)} files): every puppet's own")
    return ({"copies": copies, "actors": made, "twins": twins, "files": files} if made else None), new_ai, new_gai


def grown_heaps(row, grown):
    """An item's ActorInfo row with room for the shapes or materials a model's piece has over the game's (coop_models
    SHAPE_HEAP: the game sizes both heaps for its own piece). No more than the game's: the row as it is."""
    if grown <= 0:
        return row
    row = dict(row)
    for key, each in (("InstanceHeapSize", coop_models.SHAPE_HEAP), ("PreActorRenderInfoHeapSize",
                                                                    coop_models.SHAPE_PRE_HEAP)):
        old = row.get(key)
        if old is not None:
            size = int(_num(old)) + each * grown
            row[key] = type(old)(size) if isinstance(old, byml._Num) else size
    return row


def write_skin_weapons(sk, skin_id, index, out_romfs, self_dir, dicts, t, w, ai_rows, gai_rows, new_ai, ai, gai, mine,
                       game_read, blade_copies, log=print):
    """design-model-folder-weapons-0152: the swords, shields and sheaths of a model-only skin (coop_models.check_weapons).
    Each sheath: the actor <sheath>_Skin_<id>, the game's with the model's piece under a project of the skin's own; one
    whose clips are bound to its model project (look_items.keeps_project: the Biggoron's) stays in the game's project
    under a FmdbName of its own (S<index>_...), as the shields' twins. Each sword with a piece of the model (its own, a
    sub model or its sheath): coop_models.SWORD_COPIES copies <item>_Skin_<id>_W<k>, each with a project of its own (the
    blade's values live with the model resource), and the wearer's self file. What the model does not bring there is the
    game's, in the wearer copies' neutral colours. Each shield (phase 2): in the game's project as such a sheath, one copy
    <item>_Skin_<id> for every wearer and the wearer's self file. Returns ({item: [copies] or a shield's copy},
    {romfs path: self file}, files)."""
    gear, self_files, files = {}, {}, []
    table = sk.weapon_table
    if not sk.weapons:
        return gear, self_files, files

    def entry_of_pack(data):
        return ((len(data) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN

    def put_file(rel, data):
        w(os.path.join(out_romfs, rel), data)
        mine[rel] = (skin_id, hashlib.sha256(data).hexdigest())
        files.append(rel)

    def put_model(rel, raw, size):
        if rel not in mine:
            put_file(rel, raw)
            t.add_new(strip_zs(rel), size)

    def put_actor(actor, pack, row, gai_row):
        rel = f"Pack/Actor/{actor}.pack.zs"
        put_file(rel, dicts.compress(pack, PACK_DICT))
        t.add_new(strip_zs(rel), entry_of_pack(pack))
        ai.append(row)
        gai.append(dict(gai_row, __RowId=actor))

    def put_self(item, members, changed, ap, info, info_path, grown):
        """The wearer's self file: the game's item under its own name ('members': its pack, 'changed': the self file's),
        its entries: the game's plus what each file grew by (grown_entry)."""
        ap_path, rel = look_items.actor_param_path(item), f"Pack/Actor/{item}.pack.zs"
        pack = sarc.write(changed)
        w(os.path.join(self_dir, skin_id, f"{item}.pack.zs"), dicts.compress(pack, PACK_DICT))
        self_files[rel] = f"{skin.SELF_DIR}/{skin_id}/{item}.pack.zs"
        t.set(ap_path, grown_entry(t, ap_path, members, ap))
        if info is not None:
            t.add_new(info_path, chain_entry(t, look_items.model_info_chain(members, item), info, members))
        t.set(strip_zs(rel), max(t.get(strip_zs(rel)) or 0, entry_of_pack(pack)))
        if grown:
            # (the item's one row: a bigger heap is fine for the game's own piece; another model's row before counts)
            base = next((r for r in reversed(new_ai) if r.get("__RowId") == item), ai_rows[item])
            row = grown_heaps(ai_rows[item], grown)
            ai.append(dict(base, **{key: max(row[key], base[key], key=lambda n: int(_num(n)))
                                    for key in ("InstanceHeapSize", "PreActorRenderInfoHeapSize") if key in row}))

    def put_piece(item, g, piece):
        """The actor <item>_Skin_<id> of a sheath or shield; None (one line) when the game's pack does not take it."""
        actor, members = skin.gear_name(item, skin_id), g["members"]
        if item not in ai_rows:
            log(f"skin {skin_id}: {item} left out: it is no actor of this game")
            return None
        try:
            raw = read(piece["path"])
            if look_items.keeps_project(members, item):
                tag = coop_models.fmdb_tag(index)
                fmdb = look_items.copy_fmdb(g["fmdb"], tag)
                model = f"Model/{g['project']}.{fmdb}.bfres.zs"
                raw = recompress(dicts, raw, look_items.model_in_project(piece["data"], g["project"], g["fmdb"], tag),
                                 level=3)
                pack, ap, info = look_items.copy_pack_as(members, item, actor, tag=tag)
                row = look_items.info_row_as(ai_rows[item], actor, fmdb=fmdb)
            else:
                project = coop_models.gear_project(skin_id, item)
                model = f"Model/{project}.{g['fmdb']}.bfres.zs"
                pack, ap, info = look_items.copy_pack_as(members, item, actor, project)
                row = look_items.info_row_as(ai_rows[item], actor, project)
            chain = look_items.model_info_chain(members, item)
        except (ValueError, KeyError) as e:   # (TunicError and ModelError are ValueErrors)
            log(f"skin {skin_id}: {item} left out, the game's stays: {e}")
            return None
        put_model(model, raw, piece["size"])
        put_actor(actor, pack, grown_heaps(row, piece["grown"]), gai_rows.get(item, {}))
        t.add_new(look_items.actor_param_path(actor),
                  chain_entry(t, [look_items.actor_param_path(item)], ap, members))
        t.add_new(look_items.model_info_path(actor), chain_entry(t, chain, info, members))
        return actor
    pieces = {(p["project"], p["fmdb"]): (rel, p) for rel, p in sk.weapons.items()}
    sheaths = {}   # the game's sheath actor -> the model's
    for sheath, g in table["sheaths"].items():
        rel, piece = pieces.get((g["project"], g["fmdb"]), (None, None))
        if piece is None:
            continue
        actor = put_piece(sheath, g, piece)
        if actor is not None:
            sheaths[sheath] = actor
    shields = {}   # the game's shield -> the model's copy
    for item, g in table["shields"].items():
        _, piece = pieces.get((g["project"], g["fmdb"]), (None, None))
        if piece is None:
            continue
        if not look_items.keeps_project(g["members"], item):   # (never a shield that would hang turned on the back)
            log(f"skin {skin_id}: {item} left out: the game's {item} pack is not one this piece fits")
            continue
        actor = put_piece(item, g, piece)
        if actor is None:
            continue
        shields[item] = actor
        if self_dir:
            info_path = coop_models.gear_info_path(skin_id, item)
            out, ap, info = coop_models.shield_pack(g["members"], item, info_path, coop_models.fmdb_tag(index))
            put_self(item, g["members"], out, ap, info, info_path, piece["grown"])
    for item, g in table["swords"].items():
        members, project, param = g["members"], g["project"], g["param"]
        made = [f for f in g["fmdbs"] if (project, f) in pieces]
        sheath = sheaths.get(g["sheath"])
        if not made and sheath is None:
            continue
        if item not in ai_rows:
            log(f"skin {skin_id}: {item} left out: it is no actor of this game")
            continue
        grown = sum(pieces[project, f][1]["grown"] for f in made)
        info_chain = look_items.model_info_chain(members, item)
        ap_path = look_items.actor_param_path(item)
        weapon = None
        for k in range(1, coop_models.SWORD_COPIES + 1):
            actor = coop_models.sword_copy(skin_id, item, k)
            own = coop_models.sword_project(skin_id, item, k)
            for f in g["fmdbs"]:
                model = f"Model/{own}.{f}.bfres.zs"
                if f in made:
                    piece = pieces[project, f][1]
                    put_model(model, read(piece["path"]), piece["size"])
                    continue
                rel = f"Model/{project}.{f}.bfres.zs"
                raw = game_read(rel)
                data = dicts.decompress(raw)
                if k <= blade_copies:   # (the wearer copies' own textures: never the ones your Link's colour paints)
                    data, named = look_items.blade_model_for(data, k)
                    raw = recompress(dicts, raw, data, level=3) if named else raw
                put_model(model, raw, t.get(strip_zs(rel)) or len(data))
            info_path = look_items.model_info_path(actor)
            out, ap, info, weapon = coop_models.sword_pack(members, item, param, actor, info_path,
                                                           {f: own for f in g["fmdbs"]}, made, sheath, skin_id)
            row = look_items.info_row_as(ai_rows[item], actor, own)
            if coop_models.variation_of(str(row.get("ModelVariationFmabName"))) in made:
                row.pop("ModelVariationFmabName")
                row.pop("ModelVariationFmabFrame", None)
            put_actor(actor, sarc.write(out), grown_heaps(row, grown),
                      coop_models.drop_variations(dict(gai_rows.get(item, {})), made))
            t.add_new(look_items.actor_param_path(actor), chain_entry(t, [ap_path], ap, members))
            t.add_new(info_path, chain_entry(t, info_chain, info, members))
            gear.setdefault(item, []).append(actor)
        if weapon is not None:
            t.add_new(coop_models.weapon_info_path(skin_id, item), chain_entry(t, [param], weapon, members))
        if not self_dir:
            continue
        # Your own Link: the game's item under its own name, naming the model's piece; what the model does not bring
        # stays the game's own (its project, its colours).
        own = coop_models.gear_project(skin_id, item)
        for f in made:
            piece = pieces[project, f][1]
            put_model(f"Model/{own}.{f}.bfres.zs", read(piece["path"]), piece["size"])
        info_path = coop_models.gear_info_path(skin_id, item)
        out, ap, info, _ = coop_models.sword_pack(members, item, param, item, info_path, {f: own for f in made}, made,
                                                  sheath, skin_id)
        put_self(item, members, out, ap, info, info_path, grown)
    if gear or sheaths or shields:
        log(f"skin {skin_id}: weapons " + ", ".join([f"{i} ({len(c)} copies)" for i, c in gear.items()]
                                                    + sorted(sheaths.values()) + sorted(shields.values())))
    gear.update(shields)
    return gear, self_files, files


class _StagedTable:
    """A size table's changes held back (write_skins: a skin's entries go in only when it is built whole)."""

    def __init__(self, table):
        self.table = table
        self.changes = {}  # path -> (how, size)

    def get(self, path):
        if path in self.changes:
            return self.changes[path][1]
        return self.table.get(path)

    def add_new(self, path, size):
        self.changes[path] = ("add_new", size)

    def set(self, path, size):
        self.changes[path] = ("set", size)

    def commit(self):
        for path, (how, size) in self.changes.items():
            getattr(self.table, how)(path, size)


def write_skins(romfs, out_romfs, dicts, table, skins, ai_rows=None, new_ai=None, new_gai=None, log=print,
                self_dir=None, game_has=None, game_read=None, effects=False, lift_param=None, gai_rows=None,
                blade_copies=0):
    """Reads each character model mod (skin.load) and writes its own new files, its AS root copy and
    its copies of the gear it changes (skin.gear_items, `<item>_Skin_<id>`, rows into `new_ai` and
    `new_gai`) into the pack, with their size-table entries. `skins`: [(id, mod folder)]. With
    `self_dir`, also your own Link's player packs per age (skin.self_pack) into `self_dir/<id>/`,
    listed in the entry's `self_files` ({romfs path: file beside the pack}) for the kit to put in place
    when you wear that skin. With `effects`, also each mod's own copies of the game's effect files
    (skin.effect_files) as they are. Returns [(skin.Skin, {variant: AS root copy or None}, manifest entry)].
    A skin that cannot be built (a broken mod, a file another skin has with other contents) is left out
    with a line in the log; the others and the rest of the pack are built. `game_has(path)`: whether the
    game's romfs has that file (default: a file under `romfs`); `game_read(path)`: its bytes (default: read
    under `romfs`). A .nup build gives both through its reader: `romfs` there holds only some files.
    `lift_param` (liftable_param(), row 419): your own Link's Player_Child pack in a skin gets Ruto's LiftableRef too
    (add_player_liftable), as the game's own one does (write_player_liftable), so a skin wearer is lifted natively.
    `gai_rows` (the game's GameActorInfo rows by name) and `blade_copies` (the pack's wearer copies): write_skin_weapons'."""
    ai_rows = ai_rows or {}
    gai_rows = gai_rows or {}
    new_ai = new_ai if new_ai is not None else []
    new_gai = new_gai if new_gai is not None else []
    game_members = {}
    for v in VARIANTS:
        p = os.path.join(romfs, "Pack", "Actor", f"Player_{v}.pack.zs")
        if os.path.isfile(p):
            game_members[v] = sarc.read(dicts.decompress(read(p)))
    out = []
    seen = set()
    written = {}  # path -> (skin id, sha256): files the skins wrote, shared when the same
    dumped = game_has is None   # (the game is the folder `romfs`, not a .nup's reader)
    if game_has is None:
        game_has = lambda path: os.path.isfile(os.path.join(romfs, path))  # noqa: E731
    if game_read is None:
        game_read = lambda path: read(os.path.join(romfs, path))  # noqa: E731
    # (a file the game or this build has already: never by its size-table row alone, which another path with the same
    # crc32 may own; nor by the file alone, which an earlier build may have left there). The row decides only for a
    # folder the game's dump lacks whole (one cut short): its files cannot be looked up there.
    def name_taken(path):
        if game_has(path):
            return True
        return table.get(strip_zs(path)) is not None and (
            os.path.isfile(os.path.join(out_romfs, path))
            or (dumped and not os.path.isdir(os.path.join(romfs, os.path.dirname(path)))))

    game_tables = glob.glob(os.path.join(romfs, "System", "Resource", "ResourceSizeTable.Product.*.rsizetable.zs"))
    game_table = ("System/Resource/" + os.path.basename(game_tables[0])) if len(game_tables) == 1 else None

    def one(skin_id, mod_dir, w, t, ai, gai, mine, index):
        """One skin, into w (writes), t (size table), ai/gai (rows) and mine (its files): kept only when
        it is whole, so a broken mod costs only its own skin."""
        # (design-custom-models-0145: a model-only folder is checked against, and built from, the game's own player)
        sk = skin.load(skin_id, mod_dir, dicts, read, game_table, game=(game_members, game_read, game_has, t, written, name_taken))
        for note in sk.notes:
            log(f"skin {skin_id}: {note}")
        variants = skin.check_changes_model(sk, game_members, flatten_actor_param)
        items = []  # (path, bytes) for the skin's hash
        files = []
        taken = skin.new_files(sk, t, written, name_taken)
        # A model project another skin has with other contents (an outfit variant of the same mod) is
        # moved to a name of its own, <project>_<id>, with every ModelProjectName naming it (skin.py).
        # Only the skin's own model projects (its player models and its gear's) are renamed: a project
        # such as the game's Player_Adult, under which a mod adds a file, is named everywhere in its packs
        # for the game's own files too. A file of other contents there keeps the first skin's copy.
        own = {skin.model_info(sk.members[v], flatten_actor_param(sk.members[v], f"Player_{v}"))[1]
               for v in variants}
        own |= {g[3] for g in skin.gear_items(sk, dicts, read, game_has, game_read)}
        own.discard(None)
        renames = {}
        kept = []
        for f in taken:
            proj = skin.project_of(f)
            if proj and proj not in renames and f in written and \
                    written[f][1] != hashlib.sha256(read(sk.path(f))).hexdigest():
                if proj in own:
                    renames[proj] = skin.unique_project(proj, skin_id)
                else:
                    kept.append(f)
        if kept:
            log(f"skin {skin_id}: " + ", ".join(kept) + " differ from another skin's; that skin's copy is used "
                "(not this skin's model)")
            taken = [f for f in taken if f not in kept]
        if renames:
            for v in list(sk.members):
                sk.members[v] = skin.rename_projects(sk.members[v], renames)
            log(f"skin {skin_id}: model project " + ", ".join(f"{a} -> {b}" for a, b in renames.items())
                + " (another skin has it with other files)")
        sk.renames = renames
        for src in taken:
            f = skin.renamed_path(src, renames)
            raw = read(sk.path(src))
            digest = hashlib.sha256(raw).hexdigest()
            if f in written:
                other, other_digest = written[f]
                if other_digest != digest:
                    # Two versions of one mod (an outfit variant) name their models the same: only one
                    # of them can be in the pack until skins get files of their own names.
                    raise BuildError(f"{f} is also in skin {other} with other contents "
                                     f"(two versions of one mod, or two mods with a file of one name); only one of them can be in the pack")
                items.append((f, raw))
                files.append(f)
                continue  # the same file: shared
            mine[f] = (skin_id, digest)
            w(os.path.join(out_romfs, f), raw)
            # (the model-only form: the entries its checks measured, coop_models K10; never raw + a margin for a model)
            # (the mod's own table: its entry only where the file fits in it, rstb.file_entry)
            size = sk.sizes.get(src)
            if size is None:
                data = dicts.decompress(raw) if f.endswith(".zs") else raw
                size = rstb.file_entry(strip_zs(src), len(data),
                                       sk.table.get(strip_zs(src)) if sk.table is not None else None)
            t.add_new(strip_zs(f), size)
            items.append((f, raw))
            files.append(f)
        # --skin-effects: the mod's own copies of the game's effect files (Effect/, ELink2/), such as a recoloured
        # sword glow. The game finds effects by its own names, so these go in as they are: every sword with that
        # effect shows it in this game, not only the skin's. Only a path the game has, exactly (another version's
        # link table is skipped, with a line); a mod's new effect resource is new_files' (once). Each skin's own
        # copy counts in its hash, whichever skin's copy the pack holds.
        fx, fx_skipped = skin.effect_files(sk, game_has) if effects else ((), ())
        for f in fx_skipped:
            log(f"skin {skin_id}: {f} left out: the game has no such effect file (another version?)")
        for f in fx:
            raw = read(sk.path(f))
            digest = hashlib.sha256(raw).hexdigest()
            items.append((f, raw))   # (the skin's own copy in its hash, whatever another skin brings)
            files.append(f)
            if f in written:
                if written[f][1] != digest:
                    log(f"skin {skin_id}: {f} differs from skin {written[f][0]}'s; that skin's is used")
                continue
            mine[f] = (skin_id, digest)
            w(os.path.join(out_romfs, f), raw)
            data = dicts.decompress(raw) if f.endswith(".zs") else raw
            t.set(strip_zs(f), max(t.get(strip_zs(f)) or 0,
                                   (sk.table.get(strip_zs(f)) if sk.table is not None else None) or 0,
                                   (len(data) + 0x1F) & ~0x1F))
        as_refs = {}
        for v in variants:
            items.append((f"Pack/Actor/Player_{v}.pack", sarc.write(sk.members[v])))
            src = f"AS/Player_{v}.root.asb.zs"
            if os.path.isfile(os.path.join(sk.romfs, src)):
                raw = read(os.path.join(sk.romfs, src))
                dst = skin.as_path(skin_id, v)
                w(os.path.join(out_romfs, dst + ".zs"), raw)
                game_size = t.get(strip_zs(src))
                mod_size = sk.table.get(strip_zs(src)) if sk.table is not None else None
                size = max(game_size or 0, mod_size or 0) or len(dicts.decompress(raw)) + PACK_SIZE_MARGIN
                t.add_new(dst, size)
                items.append((dst, raw))
                files.append(dst + ".zs")
                as_refs[v] = dst
            else:
                as_refs[v] = None  # the mod keeps the game's AS: so does its puppet
        self_files = {}
        for v in variants if self_dir else ():
            # Your own Link: the mod's player pack with its ASRef on the skin's own AS copy, so the puppets
            # keep the game's AS root. Put over Pack/Actor/Player_<age> only for the player who wears it.
            own = sk.members[v]
            if lift_param is not None and f"Player_{v}" in PLAYER_LIFT_ACTORS:
                # Row 419: the wearer's own real Link is lifted and thrown by the game's own Lifter, as without a skin.
                try:
                    before = own
                    own, _ = add_player_liftable(own, lift_param, f"Player_{v}")
                    ap = actor_param_path(f"Player_{v}")
                    t.set(ap, grown_entry(t, ap, before, own[ap]))
                except (BuildError, byml.BymlError) as e:
                    log(f"skin {skin_id}: your own Link in it is not liftable (no co-op carry): {e}")
            if sk.model_only:
                # Its ActorParam names the skin's own ModelInfo (a longer ref) and that ModelInfo is a new member.
                ap = actor_param_path(f"Player_{v}")
                t.set(ap, max(t.get(ap) or 0, grown_entry(t, ap, game_members[v], sk.members[v][ap])))
                info = coop_models.model_info_path(skin_id, v)
                t.add_new(info, max(t.get(info) or 0, len(sk.members[v][info]) + PACK_SIZE_MARGIN))
            pack = skin.self_pack(own, v, as_refs[v])
            rel_ = f"Pack/Actor/Player_{v}.pack.zs"
            fname = f"{skin_id}/Player_{v}.pack.zs"
            w(os.path.join(self_dir, fname), dicts.compress(pack, PACK_DICT))
            self_files[rel_] = f"{skin.SELF_DIR}/{fname}"
            # Its entry holds the bigger of the game's pack and this one (a bigger entry is fine for the game's).
            need = max(t.get(strip_zs(rel_)) or 0,
                       (sk.table.get(strip_zs(rel_)) if sk.table is not None else None) or 0,
                       ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            t.set(strip_zs(rel_), need)
            for path, _ in actor_param_chain(sk.members[v], f"Player_{v}"):
                mod_size = sk.table.get(path) if sk.table is not None else None
                if mod_size and mod_size > (t.get(path) or 0):
                    t.set(path, mod_size)
        for v in variants if self_dir else ():
            # The pause menu (and Character Select's page) shows your Link as another actor, PouchPlayer_<Age>, whose pack
            # names the player's model itself: without this it stays the game's Link while the world's is the model
            # (its tunics are actors of their own, put in below, so those did show).
            actor = coop_models.pouch_actor(v)
            rel_ = f"Pack/Actor/{actor}.pack.zs"
            try:
                got = skin_pouch(sk, v, dicts, read, game_read, renames)
            except Exception as e:  # noqa: BLE001 - only the menu's picture: the model itself is still made
                log(f"skin {skin_id}: the pause menu shows Link's own {v} model ({e})")
                continue
            pack, changed, before = got
            fname = f"{skin_id}/{actor}.pack.zs"
            w(os.path.join(self_dir, fname), dicts.compress(pack, PACK_DICT))
            self_files[rel_] = f"{skin.SELF_DIR}/{fname}"
            for path, data in changed.items():
                t.set(path, max(t.get(path) or 0,
                                (sk.table.get(path) if sk.table is not None else None) or 0,
                                grown_entry(t, path, before, data) if path in before else len(data) + PACK_SIZE_MARGIN))
            t.set(strip_zs(rel_), max(t.get(strip_zs(rel_)) or 0,
                                      (sk.table.get(strip_zs(rel_)) if sk.table is not None else None) or 0,
                                      ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN))
        gear = {}
        made_gear = {}   # item: (the members its copy is made from, FmdbName): the model-only form's self files below
        for item, g_members, fmdb, project, info_src in skin.gear_items(sk, dicts, read, game_has, game_read, log):
            if item not in ai_rows:
                log(f"skin {skin_id}: {item} is no actor of this game, left out")
                continue
            actor = skin.gear_name(item, skin_id)
            project = renames.get(project, project)
            pack, ap, info = skin.gear_pack(skin.rename_projects(g_members, renames), item, skin_id, fmdb, project)
            dst = f"Pack/Actor/{actor}.pack.zs"
            w(os.path.join(out_romfs, dst), dicts.compress(pack, PACK_DICT))
            t.add_new(strip_zs(dst), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            ap_size = max(t.get(actor_param_path(item)) or 0,
                          (sk.table.get(actor_param_path(item)) if sk.table is not None else None) or 0)
            # (the item's ActorParam with a longer ModelInfoRef: its entry grows by the room it grew, as grown_entry)
            t.add_new(actor_param_path(actor), max(ap_size + grown_room(g_members, [actor_param_path(item)], ap),
                                                   len(ap) + PACK_SIZE_MARGIN))
            t.add_new(f"Component/ModelInfo/{actor}.engine__component__ModelInfo.bgyml",
                          max(t.get(info_src) or 0, len(info) + PACK_SIZE_MARGIN))
            row = dict(ai_rows[item], __RowId=actor, ModelProjectName=project, FmdbName=fmdb)
            if "ActorName" in row:
                row["ActorName"] = actor
            ai.append(row)
            gai.append({"__RowId": actor})
            items.append((dst, pack))
            files.append(dst)
            gear[item] = actor
            made_gear[item] = (g_members, fmdb)
        for item, (g_members, fmdb) in sorted(made_gear.items()) if self_dir and sk.model_only else ():
            # Phase 3 (r2.3): your own Link's tunic in the model: the game's item pack naming the tunic under the
            # skin's project, put over Pack/Actor/<item> for the wearer only (the kit, as the body's self pack). The
            # puppets wear their own copies (<item>_Look<k>, <item>_Skin_<id>), never this one.
            pack, ap, info = coop_models.gear_self_pack(g_members, item, skin_id, fmdb)
            rel_ = f"Pack/Actor/{item}.pack.zs"
            fname = f"{skin_id}/{item}.pack.zs"
            w(os.path.join(self_dir, fname), dicts.compress(pack, PACK_DICT))
            self_files[rel_] = f"{skin.SELF_DIR}/{fname}"
            ap_path = actor_param_path(item)
            t.set(ap_path, max(t.get(ap_path) or 0, grown_entry(t, ap_path, g_members, ap)))
            info_path = coop_models.gear_info_path(skin_id, item)
            t.add_new(info_path, max(t.get(info_path) or 0, len(info) + PACK_SIZE_MARGIN))
            t.set(strip_zs(rel_), max(t.get(strip_zs(rel_)) or 0, ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN))
        # Its swords, shields and sheaths: "gear" names a shield's one copy and lists a sword's copies, one a wearer in
        # view (coop_skins.h DressInGear)
        weapons, own_files, made_files = write_skin_weapons(sk, skin_id, index, out_romfs, self_dir, dicts, t, w,
                                                            ai_rows, gai_rows, new_ai, ai, gai, mine, game_read,
                                                            blade_copies, log)
        gear.update(weapons)
        self_files.update(own_files)
        files.extend(made_files)
        models = {v: skin.model_info(sk.members[v], flatten_actor_param(sk.members[v], f"Player_{v}"))[1]
                  for v in variants}
        # Phase 3 (N3): a model with more bones than Link's gets a bigger instance heap (skin_heaps); the model-only
        # form has Link's skeleton (K5), so its puppets keep the player's heaps.
        sk.bones = {} if sk.model_only else skin_bones(sk, variants, dicts, read, game_read, log)
        entry = {"id": skin_id, "variants": variants, "models": models,
                 "actors": {v: skin.actor_name(v, skin_id) for v in variants},
                 "as": as_refs, "gear": gear, "self_files": self_files, "files": files,
                 # design-custom-models-0145 r2.5: the folder's hash (the same on every PC), sent in MOD_DATA coop/skin
                 "sha256": sk.hash or skin.content_hash(items), "renamed": renames,
                 "table": sk.table is not None, "form": "model" if sk.model_only else "pack",
                 "bones": {v: n for v, (n, _) in sk.bones.items()}}
        skipped = [v for v in sk.variants if v not in variants]
        log(f"skin {skin_id}: {', '.join(variants)} ({', '.join(models[v] for v in variants)}), "
            f"{len(files)} files" + (f", gear {', '.join(gear)}" if gear else "")
            + (f"; {', '.join(skipped)} unchanged, left out" if skipped else ""))
        return sk, as_refs, entry

    for index, (skin_id, mod_dir) in enumerate(skins):
        if skin_id.lower() in seen:
            log(f"skin {skin_id}: left out: the id is given twice")
            continue
        seen.add(skin_id.lower())
        writes, ai, gai, mine = [], [], [], {}
        t = _StagedTable(table)
        try:
            sk, as_refs, entry = one(skin_id, mod_dir, lambda path, data: writes.append((path, data)), t, ai, gai,
                                     mine, index)
        except Exception as e:  # noqa: BLE001 - any broken mod: its skin is left out, the pack is built
            reason = str(e) if isinstance(e, (skin.SkinError, BuildError)) else f"{type(e).__name__}: {e}"
            log(f"skin {skin_id}: left out: {reason}")
            continue
        for path, data in writes:
            write(path, data)
        t.commit()
        new_ai.extend(ai)
        new_gai.extend(gai)
        written.update(mine)
        out.append((sk, as_refs, entry))
    if self_dir:
        write_game_gear([entry for _, _, entry in out], out_romfs, dicts, table, ai_rows, gai_rows, new_ai, new_gai,
                        game_read, log)
    return out


def write_game_gear(entries, out_romfs, dicts, table, ai_rows, gai_rows, new_ai, new_gai, game_read, log=print):
    """design-model-folder-weapons-0152 phase 3: a worn model's self file changes the plain item for that whole game, so
    a puppet that wears the plain item there (texture overrides off, no copy left) would show the model's too. For each
    tunic, sword and shield a model of `entries` has a self file for: the actor <item>_Game (skin.game_name), the game's
    pack as it is (its model, its project, its clips) with the ActorParam under that name. Its other params keep the
    game's paths, which no self file writes (they name params of their own). One an item, shared by every model; each
    entry's "game_gear" {item: actor} is what the module puts on the puppets (coop_skins.h KeepGameGear). An item that
    cannot be made is left out with a line."""
    made = {}
    for entry in entries:
        entry["game_gear"] = {}
        for rel in sorted(entry["self_files"]):
            item = rel[len("Pack/Actor/"):-len(".pack.zs")]
            if not item.startswith(("Armor_", "Weapon_")):
                continue   # (your own body: every puppet is an actor of its own)
            if item not in made:
                actor = skin.game_name(item)
                made[item] = None
                try:
                    members = sarc.read(dicts.decompress(game_read(rel)))
                    ap_path, own_path = look_items.actor_param_path(item), look_items.actor_param_path(actor)
                    files = {own_path if p == ap_path else p: d for p, d in members.items()}
                    pack, row = sarc.write(files), dict(ai_rows[item], __RowId=actor)
                    entry_size = chain_entry(table, [ap_path], files[own_path], members)
                except Exception as e:  # noqa: BLE001 - this piece only: a puppet in the plain item shows the model's
                    log(f"{actor}: left out ({type(e).__name__}: {e})")
                    continue
                if "ActorName" in row:
                    row["ActorName"] = actor
                dst = f"Pack/Actor/{actor}.pack.zs"
                write(os.path.join(out_romfs, dst), dicts.compress(pack, PACK_DICT))
                table.add_new(strip_zs(dst), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
                table.add_new(own_path, entry_size)
                new_ai.append(row)
                new_gai.append(dict(gai_rows.get(item, {}), __RowId=actor))
                made[item] = actor
            if made[item]:
                entry["game_gear"][item] = made[item]
    names = sorted(a for a in made.values() if a)
    if names:
        log("models: the game's own pieces for the other players: " + ", ".join(names))


def skin_pouch(sk, variant, dicts, read, game_read, renames):
    """The pause menu's Link (PouchPlayer_<variant>) in a skin: (pack bytes, {member path: bytes} changed from the
    game's, the game's members). A pack-form mod's own PouchPlayer pack is taken as its maker made it; else the game's
    naming the model (coop_models.pouch_self_pack), for a model with Link's skeleton only. Raises BuildError (or the
    readers' errors) where the menu keeps Link: another skeleton has no clips there, and more bones than Link's do not
    fit the menu actor's heap, which the game sizes for Link's."""
    actor = coop_models.pouch_actor(variant)
    game = sarc.read(dicts.decompress(game_read(f"Pack/Actor/{actor}.pack.zs")))
    if not sk.model_only:   # (a model-only one has Link's skeleton: K5)
        fmdb, project = skin.model_info(sk.members[variant], flatten_actor_param(sk.members[variant], f"Player_{variant}"))
        want = f"Model/{project}.{fmdb}.bfres.zs"
        src = next((f for f in sk.files if skin.renamed_path(f, renames) == want), None)
        if src is None:
            raise BuildError(f"no {want} in the mod")
        mine = bfres.Bfres(dicts.decompress(read(sk.path(src)))).skeleton()
        link = bfres.Bfres(dicts.decompress(game_read(f"Model/Player_{variant}.Player_{variant}.bfres.zs"))).skeleton()
        if len(mine) > len(link):
            raise BuildError(f"the model has {len(mine)} bones, Link {len(link)}: too many for the menu's Link")
        own = os.path.join(sk.romfs, "Pack", "Actor", f"{actor}.pack.zs")
        if os.path.isfile(own):
            members = skin.rename_projects(sarc.read(dicts.decompress(read(own))), renames)
            return sarc.write(members), {p: d for p, d in members.items() if d != game.get(p)}, game
        if [(b.name, b.parent) for b in mine] != [(b.name, b.parent) for b in link]:
            raise BuildError("the model's skeleton is not Link's")
    pack, changed = coop_models.pouch_self_pack(game, sk.members[variant], variant)
    return pack, changed, game


def skin_bones(sk, variants, dicts, read, game_read=None, log=print):
    """Phase 3 (N3): {variant: (the skin model's bone count, the game player's)} for each age whose model both read; an
    age not read is left out (its puppet keeps the player's heaps, with a line)."""
    out = {}
    for v in variants:
        try:
            fmdb, project = skin.model_info(sk.members[v], flatten_actor_param(sk.members[v], f"Player_{v}"))
            want = f"Model/{project}.{fmdb}.bfres.zs"
            src = next((f for f in sk.files if skin.renamed_path(f, getattr(sk, "renames", {}) or {}) == want), None)
            if src is None:
                raise BuildError(f"no {want} in the mod")
            game_rel = f"Model/Player_{v}.Player_{v}.bfres.zs"
            game_raw = game_read(game_rel) if game_read is not None else None
            if game_raw is None:
                raise BuildError(f"no {game_rel} in the game")
            mine = bfres.Bfres(dicts.decompress(read(sk.path(src)))).skeleton()
            game = bfres.Bfres(dicts.decompress(game_raw)).skeleton()
            out[v] = (len(mine), len(game))
        except Exception as e:  # noqa: BLE001 - any model not read: that age keeps the player's heaps
            log(f"skin {sk.id}: {v} bones not counted ({e}): its puppet keeps the player's heaps")
    return out


def skin_heaps(row, bones, game_bones):
    """Phase 3 (N3): a skin puppet's ActorInfo row with InstanceHeapSize and PreActorRenderInfoHeapSize grown by the
    model's bones over Link's (each rounded up to 0x1000), as a Character Select character's take its list's (the game
    sizes both for Link's skeleton). A model with no more bones than Link's leaves the row. Returns the sizes set."""
    if not bones or not game_bones or bones <= game_bones:
        return {}
    out = {}
    for key in CHARACTER_HEAPS:
        old = row.get(key)
        if old is None:
            continue
        size = (-(-int(_num(old)) * bones // game_bones) + 0xFFF) & ~0xFFF
        row[key] = type(old)(size) if isinstance(old, byml._Num) else size
        out[key] = size
    return out


def skin_row(row, sk, variant):
    """A skin puppet's ActorInfo row: the puppet's, with the mod's model and its animation projects
    added (the retargeted ones the mod's AnimationParam lists)."""
    comps = flatten_actor_param(sk.members[variant], f"Player_{variant}")
    fmdb, project = skin.model_info(sk.members[variant], comps)
    if project:
        row["ModelProjectName"] = project
    if fmdb:
        row["FmdbName"] = fmdb
    anims = list(row.get("AnimationResources") or [])
    have = {a.get("ModelProjectName") for a in anims if isinstance(a, dict)}
    for name in skin.animation_projects(sk.members[variant], comps):
        if name not in have:
            anims.append({"ModelProjectName": name})
    if anims:
        row["AnimationResources"] = anims
    return row


def write_form_names(romfs, mod_dir, dicts, forms, log=print):
    """The strip's names (enemy_forms.NAMES_FILE beside coop_puppet.json): each made form's enemy as the game names
    it, per language (enemy_forms.game_names, from every romfs/Mals archive). No form made: no file (an old one
    removed). A language archive not read is left out with a note; the hook then shows the form's word instead."""
    path = os.path.join(mod_dir, enemy_forms.NAMES_FILE)
    made = [(f["from"], f["actor"]) for f in forms if "copy_of" not in f]
    if not made:
        if os.path.isfile(path):
            os.remove(path)
        return
    msbts = {}
    for code, archive in enemy_forms.mals_archives(os.path.join(romfs, "Mals")).items():
        try:
            members = sarc.read(dicts.decompress(read(archive)))
            if enemy_forms.NAMES_MSBT in members:
                msbts[code] = msbt.read(members[enemy_forms.NAMES_MSBT])
        except (ValueError, KeyError, OSError, struct.error) as e:  # ValueError: zs.ZsError too (a damaged .zs)
            log(f"form names: {code} not read ({e})")
    names = enemy_forms.game_names(msbts, [source for source, _ in made])
    write(path, enemy_forms.names_text(made, names).encode("utf-8"))
    log(f"form names: {len(names)} of {len(made)} form(s) named by the game, {len(msbts)} language(s)"
        f" -> {enemy_forms.NAMES_FILE}")


# Row 419 (owner 2026-12-02: "The player should literally be lifted and thrown"): the REAL young Player gets Ruto's
# LiftableRef too, so on the held player's own game the carrier's real-Player copy lifts, carries and throws our real
# Link with the game's own Lifter (no puts, no hand arc). No Lift attention client: no prompt ever offers lifting a
# real Player. The module keeps the Liftable's +0x276 bit 2 clear except during an asked co-op carry
# (coop_lift_player.h), so nothing else (baby Dodongo, hookshot, solo) can take a real Link.
# build-carry-any-age-0144 (owner 2026-12-14: every age carries every age): the real Player_Adult gets the same
# LiftableRef as Player_Child, so an adult Link is held by a carrier copy's own Lifter as a young one is.
PLAYER_LIFT_ACTORS = ("Player_Child", "Player_Adult")
PLAYER_LIFT_ACTOR = PLAYER_LIFT_ACTORS[0]


def add_player_liftable(members, lift_param, actor=PLAYER_LIFT_ACTOR):
    """`actor`'s (a PLAYER_LIFT_ACTORS name) pack members with Ruto's LiftableRef on its own ActorParam:
    (new members, liftable path)."""
    files = dict(members)
    path = actor_param_path(actor)
    if path not in files:
        raise BuildError(f"{path} is not in the pack")
    doc = byml.loads(files[path])
    comps = doc.setdefault("Components", {})
    lift_path, data, _ = add_liftable({"Components": comps}, actor, files, lift_param)
    files[path] = byml.dumps(doc)
    return files, lift_path


def write_player_liftable(romfs, out_romfs, dicts, table, lift_param, lift_chain, log=print, actor=PLAYER_LIFT_ACTOR):
    """Row 419: Pack/Actor/<actor>.pack (Player_Child, or Player_Adult: PLAYER_LIFT_ACTORS) with Ruto's LiftableRef
    (add_player_liftable). None (a note) on trouble: the puppets do not need it."""
    src = os.path.join(romfs, "Pack", "Actor", f"{actor}.pack.zs")
    if not os.path.isfile(src):
        log(f"note: real-player lift: missing {rel(romfs, src)}")
        return None
    members = sarc.read(dicts.decompress(read(src)))
    try:
        files, lift_path = add_player_liftable(members, lift_param, actor)
    except (BuildError, byml.BymlError) as e:
        log(f"note: real-player lift left out: {e}")
        return None
    pack = sarc.write(files)
    dst_rel = f"Pack/Actor/{actor}.pack.zs"
    write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
    key = strip_zs(dst_rel)
    table.set(key, max(table.get(key) or 0, ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN))
    ap = actor_param_path(actor)
    table.set(ap, grown_entry(table, ap, members, files[ap]))
    size = chain_entry(table, lift_chain, files[lift_path])
    table.add_new(lift_path, size)
    log(f"{actor}: Ruto's LiftableRef -> {lift_path} ({size}), {len(pack)} bytes -> {dst_rel}")
    return {"pack": dst_rel, "param": lift_path, "size": size}


def fetch_from_game(romfs, game_reader, rels):
    """Owner-0140 (a .nup kit made no enemy form: 'no Enemy_Stalchild in this romfs'): a .nup build extracts only the
    files extract_nup names, and the forms' sources were not among them. Each of `rels` missing under `romfs` is
    written there from `game_reader` (hud.NupReader) when the game has it. No reader (a RomFS folder): nothing."""
    if game_reader is None:
        return
    for r in rels:
        dst = os.path.join(romfs, *r.split("/"))
        if os.path.isfile(dst):
            continue
        try:
            data = game_reader.read(r)
        except (nup.NupError, KeyError, OSError, ValueError):
            continue
        nup.write_under(romfs, r, data)


def forms_game_files(game_reader):
    """RomFS paths write_enemy_forms reads: each enemy_forms.FORMS enemy's pack, the packs of the forms' attack files
    (Link's sword's collection, the SensorHitParams) and the newest AI.Global pack."""
    rels = [f"Pack/Actor/{source}.pack.zs" for source, _name in enemy_forms.FORMS]
    rels += [f"Pack/Actor/{shot}.pack.zs" for shot in enemy_forms.form_shot_packs()]  # (R3 + actions-all P4: the shots)
    rels += [enemy_forms.FORM_ATTACK_COLLECTION_PACK, enemy_forms.FORM_SENSOR_HIT_PACK]
    globals_ = sorted(game_reader.glob(f"Pack/{enemy_forms.AI_GLOBAL_GLOB}"),
                      key=lambda r: enemy_forms._product(r.split("/")[-1]) or 0)
    return rels + globals_[-1:]


def write_form_icons(romfs, out_romfs, dicts, table, forms, log=print, game_reader=None):
    """Row 342 P-ICONS: each made form's icon (form_icons.make_icons over write_enemy_forms's `forms`, its copies
    left out: the copy is the same enemy, as write_form_names) into
    out_romfs, compressed as the game's template icon is, its size-table entry the template's (same texture size and
    layout: only the pixels and the name change) or its own size. Returns the paths written."""
    made = [(f["from"], f["actor"]) for f in forms if "copy_of" not in f]
    if not made:
        return []
    template_rel = form_icons.icon_path(form_icons.TEMPLATE_ICON)
    template_path = os.path.join(romfs, *template_rel.split("/"))
    fetch_from_game(romfs, game_reader, [template_rel])
    if not os.path.isfile(template_path):
        log(f"Form icons: not made (no {template_rel} in the romfs); the swap menu shows names only.")
        return []
    template_raw = read(template_path)

    def read_romfs(path):
        f = os.path.join(romfs, *path.split("/"))
        fetch_from_game(romfs, game_reader, [path])   # (a .nup build: the compendium models are not extracted)
        return dicts.decompress(read(f)) if os.path.isfile(f) else None

    try:
        icons = form_icons.make_icons(made, read_romfs, log)
    except (form_icons.IconError, bfres.BfresError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
        log(f"Form icons: not made ({e}); the swap menu shows names only.")
        return []
    template_size = table.get(strip_zs(template_rel))
    written = []
    for path, data in sorted(icons.items()):
        write(os.path.join(out_romfs, *path.split("/")), recompress(dicts, template_raw, data))
        key = strip_zs(path)
        size = max(template_size or 0, len(data) + PACK_SIZE_MARGIN)
        table.add_new(key, size)
        written.append(path)
    log(f"Form icons: {len(written)} of {len(made)} forms have a picture ({form_icons.ICON_DIR})")
    return written


def write_pick_icons(romfs, out_romfs, dicts, table, log=print, game_reader=None):
    """design-trial-pictures-0145 job A: the Trial of Courage cards' pictures (pick_icons.make_icons) into out_romfs,
    as write_form_icons writes the forms' (compressed as the game's template icon, size-table entry the template's or
    its own). Returns the names written: coop_puppet.json "pick_icons" ([] when none could be made: the cards keep
    their stand-ins)."""
    template_rel = form_icons.icon_path(form_icons.TEMPLATE_ICON)
    template_path = os.path.join(romfs, *template_rel.split("/"))
    fetch_from_game(romfs, game_reader, [template_rel])
    if not os.path.isfile(template_path):
        log(f"Pick icons: 0 of {len(pick_icons.PICKS)} made (no {template_rel} in the romfs); the cards keep their "
            f"stand-ins.")
        return []
    template_raw = read(template_path)

    def read_romfs(path):
        f = os.path.join(romfs, *path.split("/"))
        fetch_from_game(romfs, game_reader, [path])   # (a .nup build: the actor packs and models are not extracted)
        return dicts.decompress(read(f)) if os.path.isfile(f) else None

    try:
        icons = pick_icons.make_icons(read_romfs, log)
    except (form_icons.IconError, bfres.BfresError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
        log(f"Pick icons: 0 of {len(pick_icons.PICKS)} made ({e}); the cards keep their stand-ins.")
        return []
    template_size = table.get(strip_zs(template_rel))
    written = []
    for path, data in sorted(icons.items()):
        write(os.path.join(out_romfs, *path.split("/")), recompress(dicts, template_raw, data))
        size = max(template_size or 0, len(data) + PACK_SIZE_MARGIN)
        table.add_new(strip_zs(path), size)
        written.append(path.split("/")[-1][:-len(".bntx.zs")])
    return written


def write_enemy_forms(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log=print):
    """Row 342 (`--enemy-forms`): each enemy_forms.FORMS actor, from the enemy's own pack and the child player's
    affiliation. An enemy missing from this romfs is left out with a note. Returns the manifest's "forms"."""
    src = os.path.join(romfs, "Pack", "Actor", "Player_Child.pack.zs")
    if not os.path.isfile(src):
        raise BuildError(f"missing {rel(romfs, src)}")
    player_members = sarc.read(dicts.decompress(read(src)))
    player_components = flatten_actor_param(player_members, "Player_Child")
    ai_global = enemy_forms.read_ai_global(os.path.join(romfs, "Pack"),
                                           lambda path: sarc.read(dicts.decompress(read(path))))
    # design-form-attack A1: the files the forms' attack is made from that are in no enemy's pack (Link's sword's
    # collection, the enemies' SensorHitParam in ResidentCommon); a pack missing here leaves every form out by name.
    shared = {}
    for rel_pack in (enemy_forms.FORM_ATTACK_COLLECTION_PACK, enemy_forms.FORM_SENSOR_HIT_PACK):
        path = os.path.join(romfs, *rel_pack.split("/"))
        if os.path.isfile(path):
            for k, v in sarc.read(dicts.decompress(read(path))).items():
                shared.setdefault(k, v)
    out = []
    for source, name in enemy_forms.FORMS:
        src = os.path.join(romfs, "Pack", "Actor", f"{source}.pack.zs")
        if not os.path.isfile(src) or source not in ai_rows:
            log(f"{name}: no {source} in this romfs, left out")
            continue
        members = sarc.read(dicts.decompress(read(src)))
        try:
            kept_ai = enemy_forms.check_form(members, source, name, ai_global, flatten_actor_param, ref_to_member)
            files = enemy_forms.build_form(members, source, name, player_members, player_components,
                                           flatten_actor_param, collect_members, ref_to_member, actor_param_path,
                                           ai_global, shared)
            # design-form-kinds-families-0143 R3 (phase 4): a shooter's own shot and its copy's; none made: the kind
            # is left out (its Shooter would make the enemy's shot, which hurts players and not enemies).
            # design-form-actions-all P4: a holder's shot (the Big Octo's bubble) the same way, on the player's side.
            shot_source = enemy_forms.form_shot_source(name)
            shot_members, shots = None, {}
            if shot_source:
                shot_src = os.path.join(romfs, "Pack", "Actor", f"{shot_source}.pack.zs")
                if not os.path.isfile(shot_src) or shot_source not in ai_rows:
                    raise enemy_forms.FormError(f"no {shot_source} (its shot) in this romfs")
                shot_members = sarc.read(dicts.decompress(read(shot_src)))
                parent = enemy_forms.FORM_SHOT_PARENTS.get(shot_source)
                if parent:
                    parent_src = os.path.join(romfs, "Pack", "Actor", f"{parent}.pack.zs")
                    if not os.path.isfile(parent_src):
                        raise enemy_forms.FormError(f"no {parent} (its shot's parent) in this romfs")
                    for k, v in sarc.read(dicts.decompress(read(parent_src))).items():
                        shot_members.setdefault(k, v)
                shot_shared = {**{k: player_members[k] for k in (enemy_forms.FORM_TARGET_COLLECTION,)
                                  if k in player_members}, **shared}
                holder_shot = name in enemy_forms.FORM_HOLDER_SHOTS
                aff = player_components.get("AffiliationRef") if holder_shot else None
                aff_files = (collect_members(player_members, {"r": aff})
                             if aff and ref_to_member(aff) in player_members else {})
                shots = enemy_forms.build_shots(shot_members, shot_source, name, flatten_actor_param,
                                                ref_to_member, actor_param_path, shot_shared, aff, aff_files)
        except (enemy_forms.FormError, BuildError, byml.BymlError) as e:
            log(f"{name}: left out: {e}")
            continue
        pack = sarc.write(files)
        dst_rel = f"Pack/Actor/{name}.pack.zs"
        write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
        new_ai.append(enemy_forms.form_row(ai_rows[source], name, INFO_OVERRIDES))
        new_gai.append({"__RowId": name})
        table.add_new(strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
        # Row 342 (forms-pick-342): every param the form has of its own is sized from the game's entries of the
        # files it is made from, plus room for any growth (chain_entry; enemy_forms.param_sources).
        ap_chain = [path for path, _ in actor_param_chain(members, source)]
        table.add_new(actor_param_path(name), chain_entry(table, ap_chain, files[actor_param_path(name)], members))
        for path, src_member in enemy_forms.param_sources(members, source, name, flatten_actor_param,
                                                          ref_to_member).items():
            table.add_new(path, chain_entry(table, [src_member], files[path], members))
        # design-form-attack A1: its own PhysicsParam, ControllerSet, attack sensors and SensorHitParam, each with
        # the room of every game file merged into it.
        for path, src_chain in enemy_forms.attack_sources(members, source, name, flatten_actor_param,
                                                          ref_to_member, shared).items():
            held = {p: (members.get(p) or shared.get(p)) for p in src_chain}
            table.add_new(path, chain_entry(table, src_chain, files[path], held))
        # design-form-world-parity-0143 Phase 2 (b): its own LifeParam and DamageParameters (the enemy's and Link's
        # world numbers): the room of every game file in them.
        for path, src_chain in enemy_forms.life_sources(members, source, name, flatten_actor_param, ref_to_member,
                                                        player_members, player_components, shared).items():
            held = {p: (members.get(p) or player_members.get(p) or shared.get(p)) for p in src_chain}
            table.add_new(path, chain_entry(table, src_chain, files[path], held))
        out.append({"actor": name, "from": source, "pack": dst_rel, "pack_bytes": len(pack),
                    "members": sorted(files)})
        if shots:
            # R3: its own ShooterParam (the enemy's, its shot repointed) and each shot pack, sized as the form's files.
            shooter_src = ref_to_member(flatten_actor_param(members, source).get("ShooterRef"))
            own_shooter = enemy_forms.shooter_path(name)
            if own_shooter in files:
                table.add_new(own_shooter, chain_entry(table, [shooter_src], files[own_shooter], members))
            holder_src = enemy_forms.holder_source(members, source, flatten_actor_param, ref_to_member)
            own_holder = enemy_forms._own_like(holder_src, name) if holder_src else None
            if own_holder in files:  # (actions-all P4: its own ActorHolderParam, the bubble repointed)
                table.add_new(own_holder, chain_entry(table, [holder_src], files[own_holder], members))
            shot_chain = [path for path, _ in actor_param_chain(shot_members, shot_source)]
            shot_attack = enemy_forms.shot_attack_sources(shot_members, shot_source, name, flatten_actor_param,
                                                          ref_to_member, shot_shared)
            for shot, shot_files in shots.items():
                shot_pack = sarc.write(shot_files)
                shot_rel = f"Pack/Actor/{shot}.pack.zs"
                write(os.path.join(out_romfs, shot_rel), dicts.compress(shot_pack, PACK_DICT))
                new_ai.append(enemy_forms.form_row(ai_rows[shot_source], shot, INFO_OVERRIDES))
                new_gai.append({"__RowId": shot})
                table.add_new(strip_zs(shot_rel), ((len(shot_pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
                table.add_new(actor_param_path(shot),
                              chain_entry(table, shot_chain, shot_files[actor_param_path(shot)], shot_members))
                for path, src_chain in shot_attack.items():
                    if path in shot_files:
                        held = {p: (shot_members.get(p) or shared.get(p)) for p in src_chain}
                        table.add_new(path, chain_entry(table, src_chain, shot_files[path], held))
                out.append({"actor": shot, "from": shot_source, "copy_of": name, "shot": True, "pack": shot_rel,
                            "pack_bytes": len(shot_pack), "members": sorted(shot_files)})
                log(f"{shot}: the shot of {name} ({shot_source}"
                    f"{', its attack on ' + enemy_forms.FORM_ATTACK_LAYER if shot_attack else ', its own sensors kept'}"
                    f"), {len(shot_pack)} bytes -> {shot_rel}")
        log(f"{name}: from {source}, {len(files)} files, {len(pack)} bytes -> {dst_rel} ({kept_ai} AI files of its action layer kept;"
            f" {enemy_forms.check_form_attack(files, name, actor_param_path, ref_to_member, shared)} attack sensors on"
            f" {enemy_forms.FORM_ATTACK_LAYER}, collection {enemy_forms.FORM_ATTACK_COLLECTION.split('/')[-1].split('.')[0]})")
        if enemy_forms.COPY_VARIANT:
            # Row 342 P3: the other games' copy of this form (enemy_forms.make_copy_variant: no hits given or taken).
            try:
                copy, copy_files = enemy_forms.make_copy_variant(files, name, actor_param_path)
            except (enemy_forms.FormError, byml.BymlError) as e:
                log(f"{name}: no copy for the other games: {e}")
                continue
            copy_pack = sarc.write(copy_files)
            copy_rel = f"Pack/Actor/{copy}.pack.zs"
            write(os.path.join(out_romfs, copy_rel), dicts.compress(copy_pack, PACK_DICT))
            new_ai.append(enemy_forms.form_row(ai_rows[source], copy, INFO_OVERRIDES))
            new_gai.append({"__RowId": copy})
            table.add_new(strip_zs(copy_rel), ((len(copy_pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            table.add_new(actor_param_path(copy),
                          chain_entry(table, ap_chain, copy_files[actor_param_path(copy)], members))
            copy_holder_src = enemy_forms.holder_source(members, source, flatten_actor_param, ref_to_member)
            copy_holder = enemy_forms._own_like(copy_holder_src, copy) if copy_holder_src else None
            if copy_holder in copy_files:  # (actions-all P4: the copy's own ActorHolderParam, the bubble's copy)
                table.add_new(copy_holder, chain_entry(table, [copy_holder_src], copy_files[copy_holder], members))
            if enemy_forms.shooter_path(copy) in copy_files:  # (R3: the copy's own ShooterParam, its shot's copy)
                table.add_new(enemy_forms.shooter_path(copy),
                              chain_entry(table, [ref_to_member(flatten_actor_param(members, source).get("ShooterRef"))],
                                          copy_files[enemy_forms.shooter_path(copy)], members))
            out.append({"actor": copy, "from": source, "copy_of": name, "pack": copy_rel,
                        "pack_bytes": len(copy_pack), "members": sorted(copy_files)})
            log(f"{copy}: the others' copy of {name}, {len(copy_pack)} bytes -> {copy_rel}")
        # design-form-attack A3p: the copy a victim's game shows while PvP is on (enemy_forms.make_foe_variant);
        # design-form-damage D2: every kind has one (a FOE_ATTACK_OFF kind's swings no attack), hit on its own hurt sensors.
        foe_off = enemy_forms.foe_attack_off(source, members, flatten_actor_param, ref_to_member)
        if foe_off:
            log(f"{name}: its Foe swings no attack ({foe_off})")
        elif (own_attack := enemy_forms.foe_attack_param(members, source, flatten_actor_param, ref_to_member)):
            # design-form-grab phase 3 (NG4): the swallow, with no theft attribute (the guess this line names)
            log(f"{name}: its Foe swallows with its own AttackParam ({own_attack[2]} theft attribute(s) taken out of "
                f"entry 0 of {own_attack[0].split('/')[-1].split('.')[0]})")
        try:
            foe, foe_files = enemy_forms.make_foe_variant(files, name, members, source, flatten_actor_param,
                                                          ref_to_member, actor_param_path, shared)
        except (enemy_forms.FormError, byml.BymlError) as e:
            log(f"{name}: no Foe: {e}")
            foe = None
        if foe:
            foe_pack = sarc.write(foe_files)
            foe_rel = f"Pack/Actor/{foe}.pack.zs"
            write(os.path.join(out_romfs, foe_rel), dicts.compress(foe_pack, PACK_DICT))
            new_ai.append(enemy_forms.form_row(ai_rows[source], foe, INFO_OVERRIDES))
            new_gai.append({"__RowId": foe})
            table.add_new(strip_zs(foe_rel), ((len(foe_pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            table.add_new(actor_param_path(foe),
                          chain_entry(table, ap_chain, foe_files[actor_param_path(foe)], members))
            for path, src_chain in enemy_forms.foe_sources(members, source, name, flatten_actor_param,
                                                           ref_to_member, shared).items():
                held = {p: (members.get(p) or shared.get(p)) for p in src_chain}
                table.add_new(path, chain_entry(table, src_chain, foe_files[path], held))
            out.append({"actor": foe, "from": source, "copy_of": name, "foe": True, "pack": foe_rel,
                        "pack_bytes": len(foe_pack), "members": sorted(foe_files)})
            log(f"{foe}: the victims' copy of {name} (PvP: the enemy's own attack), {len(foe_pack)} bytes -> {foe_rel}")
        # Heroes and Villains: the third variant, the form with the enemy's own affiliation and attention
        # (enemy_forms.make_villain_variant); every kind that has a Foe has one.
        villain = None
        if foe:
            try:
                villain, villain_files = enemy_forms.make_villain_variant(files, name, members, source,
                                                                          flatten_actor_param, ref_to_member,
                                                                          actor_param_path)
            except (enemy_forms.FormError, byml.BymlError) as e:
                log(f"{name}: no Villain: {e}")
        if villain:
            villain_pack = sarc.write(villain_files)
            villain_rel = f"Pack/Actor/{villain}.pack.zs"
            write(os.path.join(out_romfs, villain_rel), dicts.compress(villain_pack, PACK_DICT))
            new_ai.append(enemy_forms.form_row(ai_rows[source], villain, INFO_OVERRIDES))
            new_gai.append({"__RowId": villain})
            table.add_new(strip_zs(villain_rel), ((len(villain_pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            table.add_new(actor_param_path(villain),
                          chain_entry(table, ap_chain, villain_files[actor_param_path(villain)], members))
            out.append({"actor": villain, "from": source, "copy_of": name, "villain": True, "pack": villain_rel,
                        "pack_bytes": len(villain_pack), "members": sorted(villain_files)})
            log(f"{villain}: the Villain of {name} (the enemy's own affiliation), {len(villain_pack)} bytes -> {villain_rel}")
        # D4: every row of this kind keeps the enemy's effect and sound users.
        enemy_forms.check_rows_effects(ai_rows[source], [r for r in new_ai if r.get("__RowId") in
                                                         (name, enemy_forms.copy_name(name), enemy_forms.foe_name(name),
                                                          enemy_forms.villain_name(name))])
    return out


def hv_manifest(forms):
    """design-hv-setup-menu-0144: the manifest's "hv" key, what this pack made for Heroes vs Villains, the one thing the
    game reads for its setup check (HV_READY): "spirit" (CoopSpiritFairy made) and "kinds" (each enemy whose Villain and
    Foe copies were both made, by its actor name; coop/protocol heroes_villains.hpp kHvKinds is what the mode needs)."""
    foes = {f["from"] for f in forms if f.get("foe")}
    villains = {f["from"] for f in forms if f.get("villain")}
    return {"spirit": any(f.get("actor") == spirit_fairy.SPIRIT_NAME for f in forms),
            "kinds": sorted(foes & villains)}


def write_spirit_fairy(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log=print):
    """Heroes and Villains, the spirit: `CoopSpiritFairy` from the game's own Obj_Fairy pack (spirit_fairy.py). Left out
    with a note when the game has no Obj_Fairy. Returns the manifest entries (none or one)."""
    source, name = spirit_fairy.SPIRIT_SOURCE, spirit_fairy.SPIRIT_NAME
    src = os.path.join(romfs, "Pack", "Actor", f"{source}.pack.zs")
    if not os.path.isfile(src) or source not in ai_rows:
        log(f"{name}: no {source} in this romfs, left out")
        return []
    members = sarc.read(dicts.decompress(read(src)))
    try:
        files = spirit_fairy.make_spirit_fairy(members, flatten_actor_param, actor_param_path)
        spirit_fairy.check_spirit(files, actor_param_path)
    except (ValueError, BuildError, byml.BymlError) as e:
        log(f"{name}: left out: {e}")
        return []
    pack = sarc.write(files)
    dst_rel = f"Pack/Actor/{name}.pack.zs"
    write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
    new_ai.append(enemy_forms.form_row(ai_rows[source], name, INFO_OVERRIDES))
    new_gai.append({"__RowId": name})
    table.add_new(strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
    ap_chain = [path for path, _ in actor_param_chain(members, source)]
    table.add_new(actor_param_path(name), chain_entry(table, ap_chain, files[actor_param_path(name)], members))
    log(f"{name}: from {source}, {len(files)} files, {len(pack)} bytes -> {dst_rel}")
    return [{"actor": name, "from": source, "pack": dst_rel, "pack_bytes": len(pack), "members": sorted(files)}]


def _setup_pieces(romfs, dicts, table, liftable=False, carry=False, pvp=False, perception=True, log=print):
    """The game's pieces the actor parts share (parts.py: the puppets, native and actors-small parts take this function
    in their code key): Ruto's lift pieces, the carry pose, EnemyCommon's attention clients and the perception physics.
    Read from the game on every make; nothing is written (the puppets part writes the carry files)."""
    carry_src = skeleton_src = skeleton = None
    seen_by = None
    lift_param = None
    lift_chain = None
    lift_grab = None
    lift_grab_chain = None
    carry_data = None
    if liftable:
        # Row 317 (0.13.0): the kit asks for liftable="auto" (`--puppet-liftable auto`): a romfs without Ruto's
        # pieces makes the pack without lifting (a note), never a failed pack; `--puppet-liftable` alone stays strict.
        def lift_missing(msg):
            if liftable == "auto":
                log(f"note: --puppet-liftable auto: {msg}: no lifting in this pack")
                return None
            raise BuildError(f"--puppet-liftable: {msg}")
        src = os.path.join(romfs, "Pack", "Actor", f"{LIFTABLE_SOURCE}.pack.zs")
        ruto = sarc.read(dicts.decompress(read(src))) if os.path.isfile(src) else None
        if ruto is None:
            lift_missing(f"missing {rel(romfs, src)}")
        else:
            lift_param = liftable_param(ruto)
            # Row 317 (a): Ruto's Lift attention client, so the game offers its own "Lift" at a young copy.
            lift_grab = lift_client(ruto)
            if lift_param is None:
                lift_missing(f"{LIFTABLE_SOURCE} has no LiftableRef in its pack")
            elif lift_grab is None:
                lift_param = None
                lift_missing(f"{LIFTABLE_SOURCE} has no Lift client {LIFT_CLIENT_SRC} in its pack")
            else:
                lift_chain = chain_paths(ruto, lift_param[0])
                lift_grab_chain = chain_paths(ruto, LIFT_CLIENT_SRC)
    if lift_param is None:
        lift_grab = None
    # lift-create-0121: Ruto's carried pose only with `carry` (`--puppet-carry`, on in the kit). In 0.13.0 rc1 the game
    # dropped every young copy's create (state 4) with the lift pieces on. Of them, two have no example in the game's
    # own actors: the AS root of its own whose Eaten clips name a clip of another model, and the AnimationParam that
    # retargets Ruto's animation project onto Link (each of the game's 15 IsRetarget resources is the same kind of
    # body: adult Epona onto the foal, Goron onto Goron, ...). The LiftableRef, the Lift attention sender and the
    # body are as on the game's 142 liftable actors (a PhysicsRef, no AI needed: Obj_Rupee_*, Obj_Heart_Piece). So
    # the young copy is liftable without them and a carried copy plays Link's own Eaten (the fallback below).
    if lift_param is not None and not carry:
        log("note: --puppet-liftable: no carry pose (--puppet-carry off): a carried copy plays Link's own Eaten")
    if lift_param is not None and carry:
        # Ruto's carried pose on the young copies (asb_carry): the player's AS root with the carry clips, or the
        # game's own Eaten when it cannot be made (the fallback, logged).
        carry_src = f"AS/Player_{asb_carry.CARRY_VARIANTS[0]}.root.asb"
        carry_path = os.path.join(romfs, carry_src + ".zs")
        carry_data = asb_carry.carry_as(dicts.decompress(read(carry_path))) if os.path.isfile(carry_path) else None
        skeleton_src = os.path.join(romfs, asb_carry.RUTO_MODEL + ".zs")
        if carry_data is None:
            log(f"note: --puppet-liftable: no carry AS from {carry_src}: a carried copy plays Link's own Eaten")
        elif not os.path.isfile(skeleton_src) or (skeleton := asb_carry.retarget_skeleton(
                dicts.decompress(read(skeleton_src)))) is None:
            # Without the skeleton the game refuses the retargeted AnimationParam (asb_carry.RUTO_SKELETON).
            log(f"note: --puppet-carry: no {asb_carry.RUTO_SKELETON} from {asb_carry.RUTO_MODEL}: a carried copy "
                "plays Link's own Eaten")
            carry_data = None
    clients = None
    client_chains = {}
    attention_members = {}  # (ATTENTION_SOURCE's files: the _Pvp sender and clients are sized from them)
    if pvp:
        # Row 309 (0.13.0): the kit asks for pvp="auto" (`--puppet-pvp=auto`, true PvP on by default): a romfs
        # without the pieces makes the pack without _Pvp copies (a note; the game keeps today's PvP), never a failed
        # pack; `--puppet-pvp` alone stays strict.
        def pvp_missing(msg):
            if pvp == "auto":
                log(f"note: --puppet-pvp auto: {msg}: no _Pvp copies in this pack (today's PvP)")
                return
            raise BuildError(f"--puppet-pvp: {msg}")
        src = os.path.join(romfs, "Pack", "Actor", f"{ATTENTION_SOURCE}.pack.zs")
        if not os.path.isfile(src):
            pvp_missing(f"missing {rel(romfs, src)}")
        else:
            amos = sarc.read(dicts.decompress(read(src)))
            attention_members = amos
            clients = attention_clients(amos)
            client_chains = {_client_src(c): chain_paths(amos, _client_src(c)) for c in ATTENTION_CLIENTS}
            if clients is None:
                client_chains = {}
                pvp_missing(f"{ATTENTION_SOURCE} has no EnemyCommon LockOn/AutoAim clients")
    if perception:
        src = os.path.join(romfs, "Pack", "Actor", f"{PERCEPTION_SOURCE}.pack.zs")
        seen_by = perception_members(sarc.read(dicts.decompress(read(src)))) if os.path.isfile(src) else None
        if seen_by is None:
            log(f"note: no {PERCEPTION_SOURCE} physics in this romfs: the puppets are no target of the game's perception")
        else:
            for path in seen_by:
                if table.get(path) is None:
                    raise BuildError(f"the size table has no {path}")
    return types.SimpleNamespace(seen_by=seen_by, lift_param=lift_param, lift_chain=lift_chain, lift_grab=lift_grab,
                                 lift_grab_chain=lift_grab_chain, carry_data=carry_data, carry_src=carry_src,
                                 skeleton_src=skeleton_src, skeleton=skeleton, clients=clients,
                                 client_chains=client_chains, attention_members=attention_members)


def character_mod_anims(characters, v, members, dicts, log=print):
    """The Character Select mod's changed AnimationParams of Player_<v> (character_animation_params; {} when the mod has
    no such pack). Read only: the puppets part grows their size-table entries (make_puppets)."""
    src = os.path.join(characters["dir"], "romfs", "Pack", "Actor", f"Player_{v}.pack.zs")
    if not os.path.isfile(src):
        return {}
    try:
        theirs = sarc.read(dicts.decompress(read(src)))
    except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
        log(f"characters: {characters['mod']}'s Player_{v} pack could not be read ({e}): its puppets "
            "keep the game's AnimationParam")
        theirs = {}
    return character_animation_params(members, theirs)


def make_tunics(out, log, rec, romfs, dicts, tunics):
    """The "tunics" part (parts.py): each colour's tiles and model copies, your own colour's files (self_*) and its
    look texels (write_tunics). Its pieces of coop_puppet.json."""
    self_tiles, self_dark_tiles, self_files, look_files = {}, {}, {}, {}
    tunic_files = write_tunics(romfs, os.path.join(out, "romfs"), dicts, rec.table, tunics, log,
                               self_dir=os.path.join(out, tunic.SELF_DIR), self_tiles=self_tiles,
                               self_dark_tiles=self_dark_tiles, self_files=self_files,
                               look_dir=os.path.join(out, look_live.DIR), look_files=look_files)
    return {"tunics": tunic_files, "self_tiles": self_tiles, "self_dark_tiles": self_dark_tiles,
            "self_files": self_files, "look_files": look_files}


def make_look(out, log, rec, romfs, dicts, ai_rows, gai, tunics_on, green, look_copies, blade_copies):
    """The "look" part (parts.py): the customizer's gear, metal, region and cap blocks, the gear colour copies and the
    blade copies, with their rows. tunics_on: tunics made; green: green's look texels made (the tunics part)."""
    out_romfs = os.path.join(out, "romfs")
    mod_dir = out   # (the part's folder: the pack's, or its store's temp folder)
    table, new_ai, new_gai = rec.table, rec.ai, rec.gai
    look_files = {}
    if tunics_on:
        # The gear's own texels, for the Link customizer (look_live.GEAR).
        def read_tex(name):
            p = os.path.join(romfs, "Tex", f"{name}.bntx.zs")
            return dicts.decompress(read(p)) if os.path.isfile(p) else None
        gear_blob = look_live.gear(read_tex, log)
        if gear_blob is not None:
            write(os.path.join(mod_dir, look_live.DIR, look_live.GEAR_FILE), gear_blob)
            look_files["gear"] = f"{look_live.DIR}/{look_live.GEAR_FILE}"
            log(f"look: {look_live.DIR}/{look_live.GEAR_FILE} ({len(gear_blob) >> 10} KB of gear textures)")
            # Which metalness blocks lie under which metal part (#202, look_metal).
            metal_blob = look_metal.metal(read_tex, log)
            if metal_blob is not None:
                write(os.path.join(mod_dir, look_live.DIR, look_metal.FILE), metal_blob)
                look_files["metal"] = f"{look_live.DIR}/{look_metal.FILE}"
            # Which colour blocks lie wholly on a metal part (row 185, look_metal.regions).
            region_blob = look_metal.regions(read_tex, log)
            if region_blob is not None:
                write(os.path.join(mod_dir, look_live.DIR, look_metal.REGION_FILE), region_blob)
                look_files["region"] = f"{look_live.DIR}/{look_metal.REGION_FILE}"
        # The blocks of the tunics' textures that only the cap uses (the Customize page's Cap trim,
        # look_cap), beside green.bin and gear.bin, which hold their texels (the Kokiri tunic's, the
        # Goron and Zora tunics').
        if green:
            def read_model(model):
                p = os.path.join(romfs, *look_cap.model_path(model).split("/"))
                return dicts.decompress(read(p)) if os.path.isfile(p) else None
            cap_blob = look_cap.cap(read_tex, read_model, log)
            if cap_blob is not None:
                write(os.path.join(mod_dir, look_live.DIR, look_cap.FILE), cap_blob)
                look_files["cap"] = f"{look_live.DIR}/{look_cap.FILE}"
    look_item_files = None
    if tunics_on and look_copies > 0:
        gai_rows = {r["__RowId"]: r for r in gai}
        look_item_files, rows, grows = write_look_items(romfs, out_romfs, dicts, table, ai_rows, gai_rows,
                                                        look_copies, log)
        new_ai += rows
        new_gai += grows
    blade_files = None
    if blade_copies > 0:
        gai_rows = {r["__RowId"]: r for r in gai}
        blade_files, rows, grows = write_blade_items(romfs, out_romfs, dicts, table, ai_rows, gai_rows,
                                                     blade_copies, log)
        new_ai += rows
        new_gai += grows
    return {"look_files": look_files, "look_items": look_item_files, "blade_items": blade_files}


def make_characters(out, log, rec, romfs, dicts):
    """The "characters" part (parts.py): the other players' Link models for the Character Select mod's hook
    (write_link_projects). The voices keep their own store (voice_cache.py)."""
    return {"link_projects": write_link_projects(romfs, os.path.join(out, "romfs"), dicts, rec.table, log)}


def make_puppets(out, log, rec, romfs, dicts, ai_rows, sp, heaps, sound, player_footsteps, sound_user, basic_xlink,
                 tunics, test_tunic, skins, test_skin, game_has, game_read, skin_effects, body, pvp, characters, cloth,
                 effects, link_projects, voiced, carry_seat=False, gai=(), blade_copies=0):
    """The "puppets" part (parts.py): the carry files, the skins and every puppet copy (build_pack jobs and twins), with
    their rows and size-table entries. sp: _setup_pieces. Its pieces of coop_puppet.json and what the next parts read."""
    out_romfs = os.path.join(out, "romfs")
    mod_dir = out   # (the part's folder: the pack's, or its store's temp folder)
    table, new_ai, new_gai = rec.table, rec.ai, rec.gai
    seen_by, lift_param, lift_chain, lift_grab = sp.seen_by, sp.lift_param, sp.lift_chain, sp.lift_grab
    lift_grab_chain, carry_data, clients, client_chains = sp.lift_grab_chain, sp.carry_data, sp.clients, sp.client_chains
    attention_members = sp.attention_members
    skeleton_src, skeleton, carry_src = sp.skeleton_src, sp.skeleton, sp.carry_src
    made = []
    pvp_failed = []   # pvp="auto": the _Pvp copies that could not be made (then the pack says no "pvp")
    if carry_data is not None:
        write(os.path.join(out_romfs, asb_carry.RUTO_SKELETON + ".zs"),
              recompress(dicts, read(skeleton_src), skeleton, level=3))
        # Sized as Ruto's model file it is made from (the same bytes, only names and counts changed).
        table.add_new(asb_carry.RUTO_SKELETON,
                      max(table.get(asb_carry.RUTO_MODEL) or 0, len(skeleton)) + PACK_SIZE_MARGIN)
        log(f"{asb_carry.RUTO_SKELETON}: the skeleton of Ruto's clips, from {asb_carry.RUTO_MODEL}")
        write(os.path.join(out_romfs, asb_carry.CARRY_AS + ".zs"), dicts.compress(carry_data, CARRY_AS_DICT))
        table.add_new(asb_carry.CARRY_AS, max(table.get(carry_src) or 0, len(carry_data)) + PACK_SIZE_MARGIN)
        log(f"{asb_carry.CARRY_AS}: {carry_src} with Eaten's clips on Ruto's {asb_carry.RUTO_CLIP}")
    skin_list = write_skins(romfs, out_romfs, dicts, table, skins, ai_rows, new_ai, new_gai, log,
                            self_dir=os.path.join(mod_dir, skin.SELF_DIR), game_has=game_has,
                            game_read=game_read, effects=skin_effects, lift_param=lift_param,
                            gai_rows={r["__RowId"]: r for r in gai}, blade_copies=blade_copies) if skins else []
    by_id = {sk.id.lower(): (sk, refs) for sk, refs, _ in skin_list}
    if test_skin and test_skin.lower() not in by_id:
        if any(sid.lower() == test_skin.lower() for sid, _ in skins):
            raise BuildError(f"--test-skin {test_skin}: that skin was left out (see its line above)")
        raise BuildError(f"--test-skin {test_skin}: no --skin with that id")
    worn = by_id.get(test_skin.lower()) if test_skin else None
    jobs = [(v, None) for v in VARIANTS] + [(v, c) for v in VARIANTS for c in tunics]
    jobs = [(v, c, False, None) for v, c in jobs] + ([(v, c, True, None) for v, c in jobs] if seen_by else [])
    # Each skin's puppet per age, with its quiet copy for the guard scenes when puppets are seen.
    jobs += [(v, None, q, (sk, refs)) for sk, refs, _ in skin_list for v in refs
             for q in ((False, True) if seen_by else (False,))]
    sound_lists = {}   # puppet -> the sound list its row names (the module says it when the puppet is made)
    # Each character of the Character Select mod per age it has, with its quiet copy as the skins'.
    jobs = [(*j, None) for j in jobs]
    if characters:
        jobs += [(v, None, q, None, n) for n in sorted(characters["files"]) for v in VARIANTS
                 if v in characters["files"][n] for q in ((False, True) if seen_by else (False,))]
    # Each puppet's `_Pvp` copy right after it (--puppet-pvp; off: the jobs as before).
    jobs = [(*j, False) for j in jobs]
    if clients:
        jobs = [j for job in jobs for j in (job, (*job[:5], True))]
    # Each lifting copy's twins right after it: its carry twin (CARRY_SUFFIX, with --puppet-carry and the carry files
    # made; young copies only: asb_carry.CARRY_VARIANTS, Ruto's pose is retargeted on the young skeleton) and its
    # no-lift twin (NOLIFT_SUFFIX, every LIFTABLE_VARIANTS copy); no lifting: the jobs as before.
    jobs = [(*j, None) for j in jobs]
    if lift_param is not None:
        def twin_kinds(v):
            return ("carry", "nolift") if carry_data is not None and v in asb_carry.CARRY_VARIANTS else ("nolift",)
        jobs = [j for job in jobs
                for j in ((job, *((*job[:6], k) for k in twin_kinds(job[0])))
                          if job[0] in LIFTABLE_VARIANTS else (job,))]
    mod_anims = {}   # variant: the mod's changed AnimationParams for its characters' puppets
    param_entries = {}   # member path: the game's size-table entry of a param the mod changed

    def character_anims(v, members):
        if v not in mod_anims:
            mod_anims[v] = character_mod_anims(characters, v, members, dicts, log)
            for path, data in mod_anims[v].items():
                entry = param_entries[path] = table.get(path)
                if entry is not None:
                    table.set(path, max(entry, character_param_entry(entry, members[path], data)))
                log(f"characters: the Player_{v} puppets take {characters['mod']}'s {path} (retargeted clips)")
        return mod_anims[v]

    any_body = False
    lifted = set()   # the copies made with the lift pieces (their twin follows them)
    twins = 0
    carry_twins = 0
    for v, color, quiet, own_skin, char, pvp_copy, twin in jobs:
        nolift, carry_twin = twin == "nolift", twin == "carry"
        player = f"Player_{v}"
        # A skin job, or (--test-skin) any puppet of an age the tested skin changes.
        wears = own_skin or (worn if worn and v in worn[1] and char is None else None)
        if own_skin:
            actor = skin.actor_name(v, own_skin[0].id)
        elif char is not None:
            actor = character_actor(v, char)
        else:
            actor = tunic.actor_name(v, color) if color else puppet_name(v)
        actor = quiet_name(actor) if quiet else actor
        lifting = pvp_name(actor) if pvp_copy else actor   # (a twin: the lifting copy it stands in for)
        actor = nolift_name(actor) if nolift else carry_name(actor) if carry_twin else actor
        actor = pvp_name(actor) if pvp_copy else actor
        shade = None if wears or char is not None else color or test_tunic
        project = (character_project(v, char) if char is not None else tunic.project_name(v, shade) if shade
                   else wears[0].projects.get(v) if wears else link_projects.get(v))
        # (a pack-form skin names its own model: skin_row; a model-only one its CoopSkin_ project, as a colour's)
        if wears:
            members = wears[0].members[v]
        else:
            src = os.path.join(romfs, "Pack", "Actor", f"{player}.pack.zs")
            if not os.path.isfile(src):
                raise BuildError(f"missing {rel(romfs, src)}")
            members = sarc.read(dicts.decompress(read(src)))
            if char is not None:
                mod_romfs = os.path.join(characters["dir"], "romfs")
                params = character_own_sets(character_anims(v, members), char,
                                            lambda rel: os.path.isfile(os.path.join(mod_romfs, rel)))
                for path, data in params.items():   # one entry per member path: the longest of the puppets
                    entry = param_entries[path]     # the game's: the growth counts from it, never twice
                    if data == mod_anims[v][path]:
                        continue
                    log(f"characters: {actor} names its sets in {path}: "
                        + ", ".join(r["ModelProjectName"] for r in byml.loads(data)["AnimationResources"]))
                    if entry is not None:
                        table.set(path, max(table.get(path), character_param_entry(entry, members[path], data)))
                members = {**members, **params}
        cloth_path = None
        if char is not None and cloth:
            cloth_path = character_cloth(v, char, lambda rel: os.path.isfile(
                os.path.join(characters["dir"], "romfs", *rel.split("/"))))
        # Row 317: the kit asks for body="auto" (`--puppet-body=auto`): a puppet whose body cannot be made (the
        # player's files lack a piece puppet_body needs) is built without a body AND without lifting (the lift grabs
        # the body), a note, never a failed pack; `--puppet-body` alone stays strict.
        has_body = bool(body) and not nolift
        if has_body and body == "auto" and not pvp_copy:
            try:
                puppet_body(members, flatten_actor_param(members, player), actor, cloth_path=cloth_path)
            except BuildError as e:
                log(f"note: --puppet-body auto: {actor}: {e}: this puppet has no body and is not liftable")
                has_body = False
        if pvp_copy and pvp == "auto":
            # Row 309: a _Pvp copy whose body or PvP pieces cannot be cut is left out (before anything of it is
            # written), and the whole pack then says no "pvp": the game asks for no _Pvp copy at all, so it never
            # makes an actor that is not there (CoopPuppet makes `<puppet>_Pvp` by name).
            try:
                flat = flatten_actor_param(members, player)
                puppet_body(members, flat, actor, sensors=True, cloth_path=cloth_path)
                puppet_pvp(members, flat, actor, clients, player[len("Player_"):])
            except BuildError as e:
                log(f"note: --puppet-pvp auto: {actor}: {e}: no _Pvp copies in this pack (today's PvP)")
                pvp_failed.append(actor)
                continue
        any_body = any_body or has_body or pvp_copy
        if nolift:
            # (a copy whose body could not be made is not liftable: nothing to stand in for)
            if lifting not in lifted:
                continue
            twins += 1
        if carry_twin:
            # (only a lifting copy is carried; a skin's own AS wins over the carry AS: no pose to add there. Phase 3: a
            # model-only skin keeps the game's AS, so its copy is carried in Ruto's pose as Link's is)
            if lifting not in lifted or (wears and wears[1].get(v)):
                continue
            carry_twins += 1
        puppet_lift = lift_param if (has_body or body != "auto") and not nolift else None
        pack_args = dict(basic_xlink=basic_xlink, perception=None if quiet else seen_by,
                         as_ref=wears[1][v] if wears else None, body=has_body,
                         liftable=puppet_lift, carry=carry_twin and puppet_lift is not None,
                         lift_prompt=lift_grab if puppet_lift is not None else None,   # (row 312: the _Pvp copy too)
                         pvp=clients if pvp_copy else None, cloth=cloth, cloth_path=cloth_path, effects=effects,
                         carry_seat=carry_seat)
        has_cloth = cloth
        try:
            pack, ap, names, keys = build_pack(members, v, sound, player_footsteps, sound_user, actor, project,
                                               **pack_args)
        except BuildError as e:
            # Row 313 fallback: cloth is on by default (the kit never passes --no-cloth). A puppet whose cloth cannot
            # be made (the player's files lack a cloth key, another mod's Physics clashes with it) is built as the
            # pack before row 313 (a stiff cap), a note, never a failed pack: a failed pack shows nobody (0.13.0 rc1).
            # A puppet with a body carries its cloth in the body (puppet_body), so only a body-less one falls back.
            if not cloth or has_body or pvp_copy:
                raise
            pack, ap, names, keys = build_pack(members, v, sound, player_footsteps, sound_user, actor, project,
                                               **{**pack_args, "cloth": False, "cloth_path": None})
            has_cloth = False
            log(f"note: cloth: {actor}: {e}: this puppet has no cloth physics")
        dst_rel = f"Pack/Actor/{actor}.pack.zs"
        write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
        if player not in ai_rows:
            raise BuildError(f"ActorInfo has no row {player}")
        number = characters["numbers"][char] if char is not None else None
        sound_list = puppet_sound_list_for(voiced, v, number) if voiced else None
        new_ai.append(info_row(ai_rows[player], actor, heaps.get(actor), sound, sound_list or sound_user,
                               effects=effects))
        if project:
            new_ai[-1]["ModelProjectName"] = project
        if wears:
            skin_row(new_ai[-1], wears[0], v)
            if v in (getattr(wears[0], "bones", None) or {}):
                grown = skin_heaps(new_ai[-1], *wears[0].bones[v])
                if grown and actor == skin.actor_name(v, wears[0].id):
                    log(f"skin {wears[0].id}: {v} has {wears[0].bones[v][0]} bones (Link {wears[0].bones[v][1]}): "
                        + ", ".join(f"{k} {n}" for k, n in grown.items()))
        if char is not None:
            for key, size in characters["heaps"][v].items():
                old = new_ai[-1].get(key)
                size = max(int(size), int(_num(old or 0)))
                new_ai[-1][key] = type(old)(size) if isinstance(old, byml._Num) else size
        new_gai.append({"__RowId": actor})

        pack_size = ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN
        table.add_new(strip_zs(dst_rel), pack_size)
        chain_ap = 0
        for path, _ in actor_param_chain(members, player):
            size = table.get(path)
            if wears and wears[0].table is not None:
                # A mod's own file in the chain can be bigger than the game's (its table says so).
                size = max(size or 0, wears[0].table.get(path) or 0) or None
            if size is None:
                raise BuildError(f"the size table has no {path}")
            chain_ap += size
        ap_size = max(chain_ap, len(ap) + PACK_SIZE_MARGIN)
        table.add_new(actor_param_path(actor), ap_size)
        footstep = None
        if footstep_path(actor) in names:
            path, data, src = puppet_footstep(make_actor_param(flatten_actor_param(members, player)), actor)
            if src not in members:
                raise BuildError(f"the player's footstep param {src} is not in the pack")
            # Sized as the player's file it stands in for (the game's entries run about 5.3 KB over
            # the file), plus any bytes it is longer.
            fs_size = footstep_entry(table, members, path, data, src)
            table.add_new(path, fs_size)
            footstep = {"param": path, "size": fs_size}
        if slink_path(actor) in names:
            path, data, src = puppet_slink(make_actor_param(flatten_actor_param(members, player)), actor, sound_user)
            if src not in members:
                raise BuildError(f"the player's SLink param {src} is not in the pack")
            table.add_new(path, max((table.get(src) or 0) + max(0, len(data) - len(members[src])),
                                    len(data) + PACK_SIZE_MARGIN))
        emitter = None
        if emitter_path(actor) in names:
            src = ref_to_member(flatten_actor_param(members, player).get("PerceptionEmitterRef"))
            path, data, src = puppet_emitter(members, src, actor)
            # Sized as the player's emitter param it stands in for, as the footstep param.
            em_size = max((table.get(src) or 0) + max(0, len(data) - len(members[src])), len(data) + PACK_SIZE_MARGIN)
            table.add_new(path, em_size)
            emitter = {"param": path, "size": em_size}
        body_files = None
        if has_body or pvp_copy:
            body_files = {}
            # (with the character's own cloth, as add_body writes it: a Character Select puppet's ControllerSet entry
            # is sized from the file the pack holds, never from Link's)
            for path, (data, src) in puppet_body(members, flatten_actor_param(members, player), actor,
                                                 sensors=pvp_copy, cloth_path=cloth_path).items():
                # Sized as the player's file it is cut from and every `$parent` merged into it (chain_entry).
                size = chain_entry(table, chain_paths(members, src), data, members)
                table.add_new(path, size)
                body_files[path] = size
        cloth_files = None
        if has_cloth and not (has_body or pvp_copy):
            cloth_files = {}
            base = None if quiet or not seen_by else seen_by
            for path, (data, src) in puppet_cloth(members, flatten_actor_param(members, player), actor, base,
                                                  cloth_path).items():
                # Sized as the player's file it stands in for and every `$parent` merged into it (chain_entry), as the
                # body's: the cloth is a part of his ControllerSet.
                size = chain_entry(table, chain_paths(members, src), data, members)
                table.add_new(path, size)
                cloth_files[path] = size
        lift_file = None
        if puppet_lift and v in LIFTABLE_VARIANTS:
            path = liftable_path(actor, lift_param[0])
            # Sized as Ruto's file it is cut from and every `$parent` merged into it (chain_entry).
            size = chain_entry(table, lift_chain, byml.dumps(lift_param[1]))
            table.add_new(path, size)
            lift_file = {"param": path, "size": size}
            sender, client = lift_prompt_paths(actor)
            if client in names:
                # Sized as Ruto's Lift client and every `$parent` merged into it (chain_entry); the one-line sender
                # as Ruto's own sender param, plus the margin.
                c_size = chain_entry(table, lift_grab_chain, byml.dumps(lift_grab))
                ruto_sender = f"{ATTENTION_SENDER_DIR}NpcZoraRutoChild{ATTENTION_SENDER_SUFFIX}"
                s_size = max(table.get(ruto_sender) or 0, PACK_SIZE_MARGIN)
                table.add_new(client, c_size)
                table.add_new(sender, s_size)
                lift_file["prompt"] = {"sender": sender, "client": client, "sizes": [s_size, c_size]}
            carry_anim = asb_carry.carry_animation_path(actor)
            if carry_anim in names:
                src = ref_to_member(flatten_actor_param(members, player).get("AnimationRef"))
                # Sized as the player's AnimationParam it is cut from, plus the margin.
                table.add_new(carry_anim, max(table.get(src) or 0, len(members.get(src, b""))) + PACK_SIZE_MARGIN)
                lift_file["carry"] = {"as": asb_carry.CARRY_AS, "animation": carry_anim}
        made.append({"actor": actor, "from": player, "perception": emitter, "quiet": quiet, "tunic": shade, "character": char, "model": project,
                     "skin": wears[0].id if wears else None, "pack": dst_rel, "pack_bytes": len(pack),
                     "instance_heap": _num(new_ai[-1].get("InstanceHeapSize", 0)), "param_size": ap_size,
                     "members": names, "equipment_keys": keys, "footstep": footstep, "body": body_files})
        if has_cloth:
            made[-1]["cloth"] = {"files": cloth_files, "path": cloth_path}   # (off: the manifest as before)
        if sound_list:
            sound_lists[actor] = sound_list
        if lift_file:
            made[-1]["liftable"] = lift_file  # (off: the manifest as before)
            lifted.add(actor)
        if carry_twin:
            made[-1]["carry_of"] = lifting  # the hook's CarryActor(lifting) (off: the manifest as before)
        if nolift:
            made[-1]["no_lift_of"] = lifting  # the hook's NoLiftActor(lifting) (off: the manifest as before)
        if pvp_copy:
            pvp_files = {}
            for path, (data, src) in puppet_pvp(members, flatten_actor_param(members, player), actor,
                                                clients, player[len("Player_"):]).items():
                # Sized as the file it is cut from and every `$parent` merged into it (chain_entry; the
                # sender is a file of our own beside EnemyCommon's), with room for what it grew by over them: the
                # sender and clients against ATTENTION_SOURCE's files they are cut from, not the player's (where
                # they are not, so a sender longer than EnemyCommon's had its entry alone: pack-size-guard).
                src_members = attention_members if src in attention_members else members
                size = chain_entry(table, client_chains.get(src) or chain_paths(src_members, src), data, src_members)
                table.add_new(path, size)
                pvp_files[path] = size
            prompt = (lift_file or {}).get("prompt")
            if prompt and prompt["sender"] in pvp_files:
                # Row 312: the one sender holds the PvP clients and the Lift client: sized from its bytes as packed
                # (puppet_pvp's data has no Lift ref), and never under the PvP or the lift size.
                packed = sarc.read(pack)[prompt["sender"]]
                src = f"{ATTENTION_SENDER_DIR}EnemyCommon{ATTENTION_SENDER_SUFFIX}"
                size = max(chain_entry(table, client_chains.get(src) or chain_paths(members, src), packed, members),
                           pvp_files[prompt["sender"]], prompt["sizes"][0])
                table.add_new(prompt["sender"], size)
                pvp_files[prompt["sender"]] = prompt["sizes"][0] = size
            made[-1]["pvp"] = pvp_files  # (off: the manifest as before)
        if char is None:
            log(f"{actor}: {len(names)} files, {len(pack)} bytes, {len(keys)} equipment keys -> {dst_rel}")
    if carry_twins:
        log(f"{carry_twins} carry twins (<copy>{CARRY_SUFFIX}: Ruto's carried pose; a twin the game drops is "
            "replaced by its copy for the session)")
    if twins:
        log(f"{twins} no-lift twins (<copy>{NOLIFT_SUFFIX}: a lifting copy the game drops 3x is shown without lifting)")
    if characters:
        log(f"characters: {sum(1 for m in made if m['character'] is not None)} puppets for {len(characters['files'])} "
            f"characters of the mod {characters['mod']} (CoopPuppet_<age>_C<file>, the mod's own model files)")
    return {"actors": made, "skins": [entry for _, _, entry in skin_list], "test_skin": worn[0].id if worn else None,
            "sound_lists": sound_lists, "body": bool(any_body), "pvp_failed": pvp_failed,
            # row 285: per variant, the mod's AnimationParams its puppets took (the manifest's animation_params)
            "animation_params": {v: sorted(p) for v, p in sorted(mod_anims.items()) if p}}


def make_native(out, log, rec, romfs, dicts, ai_rows, sp, characters, cloth, link_projects, pvp_on, sound,
                player_footsteps, skins=(), gai=None, voiced=None):
    """The "native" part (parts.py): the remote players' real Player copies (native_copy.add_native_copies), with their
    rows and size-table entries. pvp_on: the pack says "pvp" (no _Pvp copy left out by the puppets part). skins
    (design-custom-models-0145 phase 3): [[id, hash, {age: project}]] of the model-only skins the puppets part made: each
    gets its real Player copy CoopNative_<Age>_Skin_<id> (the module shows a wearer as it when the pack lists it).
    voiced (character_voices, with "lists"; None: no voice lists): each copy's row names the sound list its puppet's
    does (puppet_sound_list_for), so a real Player speaks with its character's voice too (fix-puppet-voices-0152)."""
    out_romfs = os.path.join(out, "romfs")
    mod_dir = out   # (the part's folder: the pack's, or its store's temp folder)
    table, new_ai, new_gai = rec.table, rec.ai, rec.gai
    # Row 11 G2 (native_copy.py): the remote players' real Player copies, CoopNative_<Age>, off this game's world.
    # G4: each Character Select character's real Player, CoopNative_<Age>_C<nnn>, with its puppet's model, clips,
    # cloth and heaps (native_copy.py); the module shows a pick as it when its pack lists it.
    native_characters = {}
    if characters:
        mod_romfs = os.path.join(characters["dir"], "romfs")
        has_file = lambda rel: os.path.isfile(os.path.join(mod_romfs, *rel.split("/")))
        for v in VARIANTS:
            src = os.path.join(romfs, "Pack", "Actor", f"Player_{v}.pack.zs")
            files = [n for n in sorted(characters["files"]) if v in characters["files"][n]]
            if not files or not os.path.isfile(src):
                continue
            members = sarc.read(dicts.decompress(read(src)))
            anims = character_mod_anims(characters, v, members, dicts, lambda *_: None)
            native_characters[v] = [
                {"file": n, "project": character_project(v, n), "params": character_own_sets(anims, n, has_file),
                 "cloth_path": character_cloth(v, n, has_file) if cloth else None, "heaps": characters["heaps"][v],
                 "sound_list": puppet_sound_list_for(voiced, v, characters["numbers"][n]) if voiced else None}
                for n in files]
    # rc17 (native-pvp-0130): in a pack that says "pvp", each copy's PvP twin (CoopNative_<Age>_Pvp, and
    # CoopNative_<Age>_C<nnn>_Pvp for a character) too, so with PvP on (the default) the other players are still
    # shown as their real Player.
    native_copies = native_copy.add_native_copies(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log,
                                                  projects=link_projects,
                                                  pvp_clients=sp.clients if pvp_on else None,
                                                  client_chains=sp.client_chains, characters=native_characters,
                                                  attention_members=sp.attention_members or None,
                                                  own_steps=sound and not player_footsteps,
                                                  sound_lists={v: puppet_sound_list(v) for v in VARIANTS} if voiced else None,
                                                  skins={v: [{"skin": sid, "project": projects[v]}
                                                             for sid, _, projects in skins or () if v in projects]
                                                         for v in VARIANTS})
    # design-native-copies-uses-0144 U2: the copies' harmless gear twins <item>_CopyGear (native_copy.add_gear_twins),
    # only beside copies; nothing wears one until the module's Director::Equip names it for a native copy.
    native_gear = native_copy.add_gear_twins(romfs, out_romfs, dicts, table, ai_rows,
                                             {r["__RowId"]: r for r in gai or ()}, new_ai, new_gai, log) \
        if native_copies else []
    return {"native_copies": [c["actor"] for c in native_copies], "native_gear": [g["actor"] for g in native_gear],
            "sound_lists": {c["actor"]: c["sound_list"] for c in native_copies if c.get("sound_list")}}


def make_actors_small(out, log, rec, romfs, dicts, ai_rows, sp, stand_in_effects, enemy_forms_on):
    """The "actors-small" part (parts.py): the shots and stand-ins, the impacts, your own Link's lift, the enemy forms,
    the spirit fairy and the forms' names, with their rows and size-table entries. Its pieces of coop_puppet.json."""
    out_romfs = os.path.join(out, "romfs")
    mod_dir = out   # (the part's folder: the pack's, or its store's temp folder)
    table, new_ai, new_gai = rec.table, rec.ai, rec.gai
    lift_param, lift_chain = sp.lift_param, sp.lift_chain
    src = os.path.join(romfs, "Pack", "Actor", f"{IMPACT_SOURCE}.pack.zs")
    template = None
    impact_members = {}  # (the source's files: the trail's and impacts' params are sized from them, effect_entry)
    if os.path.isfile(src) and IMPACT_SOURCE in ai_rows:
        impact_members = sarc.read(dicts.decompress(read(src)))
        template = impact_members.get(IMPACT_TEMPLATE)
    if template is None:
        log(f"impacts: no {IMPACT_TEMPLATE} in this romfs, left out")

    shots = []
    # The trail stand-ins (STAND_IN_EFFECTS: an AI root and AIInfo from the impacts' template) unless
    # --no-seed-trail. Issue 198: the game dropped every create of such an actor ("request dropped",
    # every run from 2026-11-12 on) while our AI roots lacked the root node flag (ainb.ROOT_FLAG,
    # fixed in ainb.oneshot_root 2026-11-29); the hook falls back to CoopShotFx_Seed if it still does.
    fx_template = template if stand_in_effects else None
    if not stand_in_effects:
        log("stand-in effects (seed trail): left out (--no-seed-trail)")
    elif template is None:
        log("stand-in effects (seed trail): left out (no AI template in this romfs)")
    for source, name in STAND_INS:
        if name in STAND_IN_EFFECTS and fx_template is None:
            continue  # (the trail stand-in is only ever the trail one; the hook needs no plain copy of it)
        src = os.path.join(romfs, "Pack", "Actor", f"{source}.pack.zs")
        if not os.path.isfile(src) or source not in ai_rows:
            log(f"{name}: no {source} in this romfs, left out")
            continue
        members = sarc.read(dicts.decompress(read(src)))
        hit = None
        if name in RIDE_HIT:  # P3: her target sensor and a Life of her own (ride_hit)
            try:
                hit = ride_hit(members, flatten_actor_param(members, source), name)
            except (BuildError, byml.BymlError) as e:
                log(f"{name}: no hit sensor or Life ({e}): another player's horse cannot be hit")
        pack, ap, names = build_stand_in(members, source, name, fx_template, hit)
        effect = name in STAND_IN_EFFECTS and fx_template is not None
        dst_rel = f"Pack/Actor/{name}.pack.zs"
        write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
        new_ai.append(stand_in_row(ai_rows[source], name, effect))
        new_gai.append({"__RowId": name})
        table.add_new(strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
        chain_ap = sum(table.get(path) or 0 for path, _ in actor_param_chain(members, source))
        ap_size = max(chain_ap, len(ap) + PACK_SIZE_MARGIN)
        table.add_new(actor_param_path(name), ap_size)
        if effect:  # its own AI, AIInfo and ELink param (sizes as for the impacts)
            for path, data in effect_files(template, name, STAND_IN_EFFECTS[name][0], None,
                                           STAND_IN_EFFECTS[name][1])[0].items():
                table.add_new(path, effect_entry(table, path, data, impact_members))
        for path, (data, h_src) in (hit or {}).items():  # sized as the files they are cut from (chain_entry)
            table.add_new(path, chain_entry(table, chain_paths(members, h_src), data, members))
        shots.append({"actor": name, "from": source, "pack": dst_rel, "pack_bytes": len(pack),
                      "param_size": ap_size, "members": names,
                      "effect": STAND_IN_EFFECTS[name][1] if effect else None})
        if hit:
            shots[-1]["hit"] = sorted(hit)
        log(f"{name}: {len(names)} files, {len(pack)} bytes -> {dst_rel}")

    for name, source in FIELD_STAND_INS:  # row 343 (listed with the shots: the hook's StandInsIn reads them there)
        src = os.path.join(romfs, "Pack", "Actor", f"{source}.pack.zs")
        if not os.path.isfile(src) or source not in ai_rows:
            log(f"{name}: no {source} in this romfs, left out")
            continue
        members = sarc.read(dicts.decompress(read(src)))
        try:
            pack, ap, names = build_field_stand_in(members, source, name)
        except BuildError as e:
            log(f"{name}: {e}; left out")
            continue
        user = byml.loads(members[ref_to_member(flatten_actor_param(members, source)["ELinkRef"])])["UserName"]
        dst_rel = f"Pack/Actor/{name}.pack.zs"
        write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
        new_ai.append(impact_row(ai_rows[source], name, user, None))
        new_gai.append({"__RowId": name})
        table.add_new(strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
        chain_ap = sum(table.get(path) or 0 for path, _ in actor_param_chain(members, source))
        ap_size = max(chain_ap, len(ap) + PACK_SIZE_MARGIN)
        table.add_new(actor_param_path(name), ap_size)
        shots.append({"actor": name, "from": source, "pack": dst_rel, "pack_bytes": len(pack),
                      "param_size": ap_size, "members": names, "effect": None, "elink": user})
        log(f"{name}: {len(names)} files, {len(pack)} bytes -> {dst_rel} (ELink user {user})")
    impacts = []
    for name, elink_user, slink_user, key in IMPACTS if template is not None else ():
        files = impact_files(template, name, elink_user, slink_user, key)
        pack = sarc.write(files)
        dst_rel = f"Pack/Actor/{name}.pack.zs"
        write(os.path.join(out_romfs, dst_rel), dicts.compress(pack, PACK_DICT))
        new_ai.append(impact_row(ai_rows[IMPACT_SOURCE], name, elink_user, slink_user))
        new_gai.append({"__RowId": name})
        table.add_new(strip_zs(dst_rel), ((len(pack) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
        for path, data in files.items():
            table.add_new(path, effect_entry(table, path, data, impact_members))
        impacts.append({"actor": name, "elink": elink_user, "slink": slink_user, "key": key,
                        "pack": dst_rel, "pack_bytes": len(pack), "members": sorted(files)})
        log(f"{name}: {key} on {elink_user or '-'} / {slink_user or '-'}, {len(pack)} bytes -> {dst_rel}")

    player_lift = []
    if lift_param is not None:
        # build-carry-any-age-0144: both real Players (PLAYER_LIFT_ACTORS), each on its own (one failing leaves the
        # other's, a note).
        player_lift = [made for actor in PLAYER_LIFT_ACTORS
                       if (made := write_player_liftable(romfs, out_romfs, dicts, table, lift_param, lift_chain, log,
                                                         actor=actor))]

    forms = []
    if enemy_forms_on:
        forms = write_enemy_forms(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log)
        # The spirit goes in the manifest's forms so other games make its copy; "copy_of" keeps it out of the names
        # and icons steps (they list only a kind's own form).
        forms += [dict(f, copy_of=f["from"]) for f in
                  write_spirit_fairy(romfs, out_romfs, dicts, table, ai_rows, new_ai, new_gai, log)]
    write_form_names(romfs, mod_dir, dicts, forms, log)
    return {"shots": shots, "impacts": impacts, "player_lift": player_lift, "forms": forms}


def make_ui(out, say, rec, romfs, dicts, stages, title_rows, pause_tab, charsel_native, forms, game_reader):
    """The "ui" part (design-pack-parts-0144 phase 3): every menu and screen the pack adds (PackRun .. form swap, the
    forms' icons), written under out (the pack's folder), sized through rec.table. -> what coop_puppet.json says of
    them. The start merge rewrites these files in place, so the part is a copy part (parts.PARTS)."""
    out_romfs = os.path.join(out, "romfs")
    table, log = rec.table, say
    # Left out for a reason of this PC (a file held open, a full disk, the icon tools missing): the part is not kept,
    # the next make tries again (a game file that does not fit is the same on every make: kept).
    soft = []

    def left(e, line):
        if isinstance(e, OSError) and not isinstance(e, (FileNotFoundError, NotADirectoryError)):
            soft.append(line)
        log(line)

    # The title screen's Host, Join and Co-op Settings rows (title_menu.py): left out on any trouble,
    # the puppets do not need them.
    # Only for Hookshot's game (--title-rows): the emulator has no title menu, its rows would do nothing.
    # All or nothing (title_menu.build writes only when every file was made).
    # One view of the game's files for every UI builder (ui_pack.PackRun): what one made is what the next reads (the
    # language archives get both steps' labels), and each size-table entry grows once from the game's original.
    stages.start("ui-run")
    ui_run = ui_pack.PackRun(romfs, table)
    # Co-op's own Characters tab (charsel_ui.py: Snail's page, picker and Customize for Link, the owner 2026-11-22),
    # with the - menu's four-tab header: only when no Character Select mod brings his (charsel_native, main:
    # charsel_native_wanted). First, through the same view: its deltas are checked against the game's own files, and
    # the title rows' and the pause menu's edits go on top of its files. The code patch goes into the pack's exefs
    # (the bytes the kit put there before the game's build: hookshot-build.ps1). All or nothing: on any trouble neither
    # the files nor the code patch (a tab whose code points at screens the game lacks would be worse than none).
    stages.start("ui-characters-tab")
    charsel_files = []
    if pause_tab and charsel_native:
        try:
            charsel_files = charsel_ui.build(romfs, out_romfs, dicts, table,
                                             lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                             log, run=ui_run)
            charsel_ui.write_code_patch(out)
        except (charsel_ui.CharselError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"characters tab: left out ({e}); the - menu keeps the game's three tabs and co-op's")
            charsel_files = []
            charsel_ui.remove_code_patch(out)
    stages.start("ui-title")
    title_files = []
    if title_rows:
        try:
            title_files = title_menu.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress, log,
                                           run=ui_run)
        except (title_menu.TitleMenuError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
            left(e, f"title menu: rows left out ({e}); the title keeps its own three, co-op uses the Minus prompt")
    # The pause menu's Multiplayer tab and page (pause_menu.py, issue 264): Hookshot's game only (--pause-tab), with
    # the co-op module that shows them (patch 0030); both stored hidden, so without the module the menu is the game's.
    # After the title rows, through the same view (ui_run): its labels join theirs in each language archive. All or
    # nothing.
    # Co-op's own - menu screen (coop_menu.py, tabs-overhaul-01110): Multiplayer, Lobby and Mods as a page of the
    # game's own right of the Map, when every file it is made from is the game's own and co-op's Characters tab is
    # made (with the Character Select mod his layout category and screens table win). Tried first without writing
    # (all of it can be made), so the pause menu leaves its page out of the strip only when the screen has it.
    stages.start("ui-coop-menu-trial")
    coop_screen = False
    if pause_tab and charsel_native:
        try:
            coop_menu.make(ui_run, dicts, recompress)
            coop_screen = True
        except (coop_menu.CoopMenuError, charsel_ui.CharselError, ui_pack.UiPackError, sarc.SarcError, OSError,
                ValueError, KeyError, IndexError, struct.error) as e:
            left(e, f"co-op's - menu screen: left out ({e}); the - menu's tabs keep their page in the strip")
    stages.start("ui-pause-tab")
    pause_files = []
    minus_tabs = False
    if pause_tab:
        try:
            pause_files = pause_menu.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress, log,
                                           run=ui_run, minus_page=not coop_screen)
            minus_tabs = pause_menu.COMMON_ARCHIVE in pause_files
        except (pause_menu.PauseMenuError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
            left(e, f"pause menu: the Multiplayer tab left out ({e}); the pause menu keeps its four")
            coop_screen = False
    stages.start("ui-coop-menu")
    if coop_screen:
        try:
            pause_files += coop_menu.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                           log, run=ui_run)
        except (coop_menu.CoopMenuError, charsel_ui.CharselError, ui_pack.UiPackError, sarc.SarcError, OSError,
                ValueError, KeyError, IndexError, struct.error) as e:   # (it was made a moment ago: never seen)
            left(e, f"co-op's - menu screen: NOT made after its trial ({e}); the - menu's tabs have no page this time")
    # The other players on the game's own maps (map_icons.py, native-ui-audit item 8): hidden copies of the map icon
    # part in MapMenu_00, after the menus' steps through the same view (ui_run), so their edits of Common are kept.
    # Hookshot's game only (the module shows them); left out on any trouble: the maps then show no other players.
    stages.start("ui-map-icons")
    if pause_tab:
        try:
            pause_files += map_icons.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                           log, run=ui_run)
        except (map_icons.MapIconsError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"map icons: left out ({e}); the maps show no other players")
    # Co-op's chat window (coop_talk.py, row 340): the talk window's layout on a screen of the banner's class, for chat
    # in the game's own talk window. Row 356: with the Character Select mod too (its layout category, screens table,
    # Common and Mals win; the kit's start merges our row, layout name, layout and messages into his copies:
    # merge_tables merge_rows / merge_members). It was made only with co-op's own Characters tab, so a kit with his
    # mod had chat on the banner. Left out on any trouble: chat stays on the banner (the module finds no CoopTalk_00).
    stages.start("ui-talk")
    talk_window = False
    if pause_tab:
        try:
            pause_files += coop_talk.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                           log, run=ui_run)
            talk_window = True
        except (coop_talk.CoopTalkError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"co-op's chat window: left out ({e}); chat stays on the banner")
    # The banner's line across the screen (banner_wide.py): the strip its text is drawn on, stored wide. Left out on any
    # trouble: the module sees no room and keeps its lines at the game's own width.
    stages.start("ui-banner")
    if pause_tab:
        try:
            pause_files += banner_wide.build(romfs, out_romfs, dicts, table,
                                             lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                             log, run=ui_run)
        except (banner_wide.BannerWideError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"the banner's wide line: left out ({e}); co-op's lines keep the game's width")
    # design-chat-global-private-0143 P1 (coop_chat.py): the chat log CoopChat_00, the game's small
    # PlayerStatus3D_00 layout (never the talk window's: fix-crash-screen-alloc-null-0144) with the game's HUD text lines added, for the room's chat in the bottom left corner. Made whenever
    # the chat window is tried (after it, in the same pack run). Left out on any trouble: the module finds no
    # CoopChat_00 and chat stays as 0.14.2 (the chat window, or the banner).
    stages.start("ui-chat")
    chat_log = False
    if pause_tab:
        try:
            pause_files += coop_chat.build(romfs, out_romfs, dicts, table,
                                           lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                           log, run=ui_run)
            chat_log = True
        except (coop_chat.CoopChatError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"co-op's chat log: left out ({e}); chat stays as before")
    # Row 342 P-MENU (form_swap_ui.py): the form swap screen CoopFormSwap_00, the item choice's layout on a screen of the
    # banner's class, only with forms made (--enemy-forms). Left out on any trouble: the module finds no screen and D-pad
    # Down keeps P1's hold toggle (coop_enemy_forms_game.h StripCanShow).
    stages.start("ui-form-swap")
    form_swap = False
    if pause_tab and forms:
        try:
            pause_files += form_swap_ui.build(romfs, out_romfs, dicts, table,
                                              lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                              log, run=ui_run)
            form_swap = True
        except (form_swap_ui.FormSwapError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"co-op's form swap screen: left out ({e}); D-pad Down keeps the hold toggle")
    rogue_made = {}   # (design-trial-hud-icons-0152: "hud_icons", the HUD's item buttons)
    # Trial of Courage P0 + P2 (rogue_ui.py, design-rogue-levelup): the pick screen CoopRoguePick_00, the run HUD
    # CoopRogueHud_00 and the result card CoopRogueResult_00, rows with no LifetimeGroup (the game never makes them; the
    # module makes them for a run, so with the mode off they cost no screen heap). Left out on any trouble (the HUD and
    # the result each on their own): the module finds no screen and says so.
    if pause_tab:
        try:
            pause_files += rogue_ui.build(romfs, out_romfs, dicts, table,
                                          lambda root, r, data: write(os.path.join(root, r), data), recompress,
                                          log, run=ui_run, made=rogue_made)
        except (rogue_ui.RogueUiError, ui_pack.UiPackError, sarc.SarcError, OSError, ValueError, KeyError,
                IndexError, struct.error) as e:
            left(e, f"Trial of Courage's screens: left out ({e})")
    # Row 342 P-ICONS (form_icons.py): each made form's picture, UI/Tex/Icon/<form actor>.bntx.zs, drawn from its
    # compendium actor in the player's own romfs (only with the swap screen: its slots are where they show). A kind
    # that cannot be drawn has none and its slot shows its name only.
    stages.start("form-icons")
    icon_files = write_form_icons(romfs, out_romfs, dicts, table, forms, log, game_reader) if form_swap else []
    if form_swap and any("copy_of" not in f for f in forms) and form_icons.have_tools():
        soft.append("form icons")
    # design-trial-pictures-0145 (pick_icons.py): the Trial of Courage cards' pictures (heart container, heart, magic
    # jars), UI/Tex/Icon/CoopPick_<X>.bntx.zs, with the Trial's screens (pause_tab). One that cannot be drawn is left
    # out and its card keeps its stand-in; the manifest lists the ones made.
    stages.start("pick-icons")
    pick_files = write_pick_icons(romfs, out_romfs, dicts, table, log, game_reader) if pause_tab else []
    return {"charsel_native": charsel_files, "title_menu": title_files, "pause_menu": pause_files,
            "minus_tabs": minus_tabs, "coop_screen": coop_screen, "talk_window": talk_window, "chat_log": chat_log, "form_swap": form_swap,
            "form_icons": icon_files, "pick_icons": pick_files,
            "hud_icons": rogue_made.get("hud_icons", 0)}, not soft


# The ui part's data beside its code (parts.code_key hashes Python only): read by charsel_ui, coop_menu and ui_pack.
UI_DATA = (("charsel", "data"), ("coopmenu", "data"), ("strings",))


def ui_data_key(folder=None):
    """SHA-256 of every file under UI_DATA (path and bytes): part of the ui part's key."""
    folder = folder or os.path.dirname(os.path.abspath(__file__))
    h = hashlib.sha256()
    for sub in UI_DATA:
        base = os.path.join(folder, *sub)
        for root, dirs, files in os.walk(base):
            dirs.sort()
            for n in sorted(files):
                p = os.path.join(root, n)
                h.update(os.path.relpath(p, folder).replace(os.sep, "/").encode("utf-8") + b"\0")
                with open(p, "rb") as f:
                    h.update(hashlib.sha256(f.read()).digest())
    return h.hexdigest()


def build(romfs, mod_dir, log=print, heaps=None, sound=True, player_footsteps=False, sound_user=None,
          tunics=(), test_tunic=None, stand_in_effects=True, basic_xlink=False, title_rows=False, pause_tab=False,
          look_copies=look_items.COPIES, perception=True, blade_copies=look_items.BLADE_COPIES,
          skins=(), test_skin=None, game_has=None, game_read=None, game_reader=None, skin_effects=False, body=False, liftable=False,
          models_key=None, pvp=False, characters=None, charsel_native=False, cloth=True, effects=True, carry=False,
          enemy_forms_on=False, voice_cache_dir=None, parts_store=None, game_key=None, stages=None, carry_seat=False,
          only=None, side=None):
    """`game_reader`: the game as a hud reader (hud.NupReader for a .nup build, whose extracted `romfs` holds no sound
    file): the Character Select voices' game files are read through it (character_voices).
    `voice_cache_dir`: the kit's voice cache folder (`--voice-cache`, voice_cache.py, row 490; None: no cache, the
    voices are made on every make as before).
    `enemy_forms_on`: the enemy forms' actors (`--enemy-forms`, enemy_forms.py, row 342; on in the kit: its pack
    is made with `--enemy-forms`, kit-paths.ps1 Get-KitPackArgs; False only for a hand-built pack without it).
    `cloth`: each puppet has a cloth Physics of its own (add_cloth, row 313; `--no-cloth`: the pack before).
    `characters`: find_characters()'s answer, for a puppet per character of the Character Select mod
    (character_actor; each with its quiet copy, as the colours). `tunics`: the tunic colours to make puppets of (puppet_pack.tunic.COLORS; each is a model,
    a tile and an actor per age, CoopPuppet_<age>_<Colour>). `test_tunic`: give the plain puppets
    that colour too (a test of the colours with a hook that knows none).
    `heaps`: {actor name: InstanceHeapSize} set outright, for tests of the heap (issue 111).
    `sound`: False builds the puppets without Link's sounds (issue 131). `player_footsteps`: keep
    the player's footstep param instead of the puppet's own (FOOTSTEP_OVERRIDES). `sound_user`: another
    SLink user for the puppets' sounds (SLINK_DIR). `basic_xlink`: the shared ActorBasic XLink param
    instead of the player's (test switch, the pack before puppet-looks). `look_copies`: how many
    players' puppets can wear gear colours of their own (puppet_pack.look_items, a pool; 0: none).
    `perception`: True makes the puppets a target of the game's perception (PERCEPTION_SOURCE), each with a
    quiet copy (quiet_name) for the scenes with stealth guards (guard_scenes); on by default (PERCEPTION_SOURCE).
    `skins`: [(id, mod folder)] character model mods to make puppets of (skin.py; each a puppet per
    age it changes, CoopPuppet_<age>_Skin_<id>). `test_skin`: one of those ids; every other puppet
    (plain and colours) wears that model too, a test with a hook that knows no skins. `skin_effects`: the
    skins' own copies of the game's effect files go into the pack too (skin.effect_files; every sword with
    that effect shows it, for everyone whose pack has the skin).
    `body`: every puppet gets a body of its own (`--puppet-body`, puppet_body; on in the kit: its pack passes it).
    `liftable`: every puppet, young and adult, gets Ruto's LiftableRef (`--puppet-liftable`, liftable_param; on in the kit).
    `pvp`: every puppet gets a `_Pvp` copy beside it (`--puppet-pvp`, add_pvp; on in the kit); the manifest
    then says "pvp": true.
    `stages`: a StageClock for the "stage <name> <s>" lines (None: one on `log`).
    `side` (design-pack-parts-0144 phase 5, with a store): called once the "characters" part is in the store; it starts
    the SIDE_PARTS in a process of their own (_start_side) and returns a wait function, called before the first of them
    here: they are then found in the store (made there, from the same keys) and placed as a reuse.
    `only` (that process): only these parts are made (and "characters", found in the store); every other part gives an
    empty piece, no voices, no tables, no manifest: the make ends after the last of them (returns None)."""
    stages = stages or StageClock(log)
    stages.start("setup")
    heaps = heaps or {}
    if not os.path.isfile(os.path.join(romfs, "Pack", "ZsDic.pack.zs")):
        raise BuildError(f"{romfs} does not look like the game's romfs (no Pack/ZsDic.pack.zs)")
    dicts = zs.Dicts.from_romfs(romfs)
    if PACK_DICT not in dicts.by_name:
        raise BuildError(f"Pack/ZsDic.pack.zs has no {PACK_DICT}")
    out_romfs = os.path.join(mod_dir, "romfs")

    ai_path = find_one(romfs, "RSDB/ActorInfo.Product.*.rstbl.byml.zs")
    gai_path = find_one(romfs, "RSDB/GameActorInfo.Product.*.rstbl.byml.zs")
    rs_path = find_one(romfs, "System/Resource/ResourceSizeTable.Product.*.rsizetable.zs")
    ai_raw, gai_raw, rs_raw = read(ai_path), read(gai_path), read(rs_path)
    ai_old = dicts.decompress(ai_raw)
    gai_old = dicts.decompress(gai_raw)
    ai = byml.loads(ai_old)
    gai = byml.loads(gai_old)
    table = rstb.Rstb.loads(dicts.decompress(rs_raw))
    ai_rows = {r["__RowId"]: r for r in ai}
    if sound and sound_user and not any(r.get("SLinkUserName") == sound_user for r in ai):
        raise BuildError(f"no actor has the SLink user {sound_user}")
    new_ai, new_gai = [], []
    # The game's pieces the actor parts share, read on every make (_setup_pieces: nothing written).
    sp = _setup_pieces(romfs, dicts, table, liftable=liftable, carry=carry, pvp=pvp, perception=perception, log=log)
    seen_by, lift_param, clients = sp.seen_by, sp.lift_param, sp.clients
    for c in list(tunics) + ([test_tunic] if test_tunic else []):
        if c not in tunic.COLORS:
            raise BuildError(f"no tunic colour {c} (have {', '.join(tunic.COLORS)})")
    tunics = list(dict.fromkeys(list(tunics) + ([test_tunic] if test_tunic else [])))

    def part(name, make, flags=None, reads=()):
        """One part of the make (parts.py; parts_store: its kept copy is used again while its key holds). make(out, log,
        rec) writes under out and sizes and rows through rec (parts.Recorder); flags: every value it takes beside the
        game and its code; reads: the parts whose key goes into its own."""
        if only is not None and name not in only and name != "characters":
            return _Skipped()
        if side_wait and name in SIDE_PARTS:
            side_wait.pop()()
        keys = [parts_store.keys.get(r) for r in reads] if parts_store is not None else ()
        return parts.run(name, make, mod_dir, store=parts_store, game=game_key, flags=flags, reads=keys, log=log,
                         table=table, rows=(new_ai, new_gai))

    side_wait = []   # (the side process's wait, once started: called before the first side part)
    tunics_off = not tunics  # --tunics none: on purpose, the kit says nothing (kit-paths.ps1)
    stages.start("tunics")
    made_tunics = part("tunics", lambda out, say, rec: make_tunics(out, say, rec, romfs, dicts, tunics),
                       {"tunics": tunics}) if tunics else {}
    tunic_files = made_tunics.get("tunics", {})
    self_tiles = made_tunics.get("self_tiles", {})
    self_dark_tiles = made_tunics.get("self_dark_tiles", {})
    self_files = made_tunics.get("self_files", {})
    look_files = dict(made_tunics.get("look_files", {}))
    tunics = [c for c in tunics if c in tunic_files]
    test_tunic = test_tunic if test_tunic in tunic_files else None
    look_copies = max(0, min(look_copies, look_items.MAX_COPIES))
    look_on = {"tunics": bool(tunics), "green": "green" in look_files, "look_copies": look_copies,
               "blade_copies": blade_copies}
    stages.start("look")
    made_look = part("look", lambda out, say, rec: make_look(out, say, rec, romfs, dicts, ai_rows, gai, look_on["tunics"],
                                                          look_on["green"], look_copies, blade_copies), look_on)
    look_files.update(made_look["look_files"])
    look_item_files, blade_files = made_look["look_items"], made_look["blade_items"]
    # R1: with the Character Select mod, the other players' Links name a project its hook never redirects.
    stages.start("characters")
    link_projects = part("characters", lambda out, say, rec: make_characters(out, say, rec, romfs, dicts)
                         )["link_projects"] if characters else {}
    if side is not None and parts_store is not None and only is None:
        wait = side()
        if wait is not None:
            side_wait.append(wait)
    # The Character Select mod's voices: each puppet its own sound list (character_voices; none: as before). The
    # --sound-user test switch names one for all. (not in the side process: no part it makes reads them)
    voices = (character_voices(characters, romfs, dicts, log, game=game_reader, voice_cache_dir=voice_cache_dir)
              if characters and sound and not sound_user and only is None else None)
    voiced = voices if voices and "lists" in voices else None
    # The mod inputs beside the game: the Character Select mod's and each skin's folder (parts.game_key: every file's
    # path, size and time), only with a store (no key is made without one).
    mod_key = parts.game_key(characters["dir"]) if characters and parts_store is not None else None
    skin_keys = [[sid, folder, parts.game_key(folder) if parts_store is not None else None] for sid, folder in skins]
    stages.start("puppets")
    made_puppets = part("puppets", lambda out, say, rec: make_puppets(
        out, say, rec, romfs, dicts, ai_rows, sp, heaps, sound, player_footsteps, sound_user, basic_xlink, tunics,
        test_tunic, skins, test_skin, game_has, game_read, skin_effects, body, pvp, characters, cloth, effects,
        link_projects, voiced, carry_seat=carry_seat, gai=gai, blade_copies=blade_copies),
        {"tunics": tunics, "test_tunic": test_tunic, "heaps": heaps, "sound": sound, "player_footsteps": player_footsteps,
         "sound_user": sound_user, "basic_xlink": basic_xlink, "skins": skin_keys, "test_skin": test_skin,
         "skin_effects": skin_effects, "body": body, "liftable": liftable, "carry": carry, "pvp": pvp,
         "perception": perception, "cloth": cloth, "effects": effects, "characters": characters, "mod": mod_key,
         "link_projects": link_projects, "voices": sorted(voiced["lists"]) if voiced else None,
         "carry_seat": carry_seat, "blade_copies": blade_copies if skins else None},
        reads=parts.READS["puppets"])
    made, sound_lists = made_puppets["actors"], made_puppets["sound_lists"]
    any_body, pvp_failed = made_puppets["body"], made_puppets["pvp_failed"]
    pvp_on = bool(clients and not pvp_failed)
    # design-custom-models-0145 phase 3: each model-only skin the puppets part made whole (its model is in the pack)
    # gets its real Player copy too (native_skins: [id, hash, {age: project}]; the same list makes the same part).
    native_skins = [[e["id"], e.get("sha256"), dict(sorted(e["models"].items()))]
                    for e in made_puppets["skins"] or () if e.get("form") == "model"]
    stages.start("native")
    made_native = part("native", lambda out, say, rec: make_native(
        out, say, rec, romfs, dicts, ai_rows, sp, characters, cloth, link_projects, pvp_on, sound, player_footsteps,
        native_skins, gai, voiced),
        {"characters": characters, "mod": mod_key, "cloth": cloth, "link_projects": link_projects, "pvp": pvp_on,
         "sound": sound, "player_footsteps": player_footsteps, "skins": native_skins,
         "voices": sorted(voiced["lists"]) if voiced else None}, reads=parts.READS["native"])
    native_copies = made_native["native_copies"]
    native_gear = made_native.get("native_gear", [])
    sound_lists = {**sound_lists, **made_native["sound_lists"]}
    stages.start("actors-small")
    if side_wait:   # (the side process fetches the same forms' files into the same romfs folder: none written by both)
        side_wait.pop()()
    if enemy_forms_on and game_reader is not None:   # (the forms' game files into the romfs folder: the part's input)
        fetch_from_game(romfs, game_reader, forms_game_files(game_reader))
        fetch_from_game(romfs, game_reader, [f"Pack/Actor/{spirit_fairy.SPIRIT_SOURCE}.pack.zs"])
    made_small = part("actors-small", lambda out, say, rec: make_actors_small(
        out, say, rec, romfs, dicts, ai_rows, sp, stand_in_effects, enemy_forms_on),
        {"stand_in_effects": stand_in_effects, "enemy_forms": enemy_forms_on, "liftable": liftable})
    shots, impacts, player_lift, forms = (made_small[k] for k in ("shots", "impacts", "player_lift", "forms"))

    # The menus and screens (make_ui): one part, after the actor parts (the form swap screen and the icons read the forms).
    # Its "ui-*" stage lines come from make_ui when it is made; a reuse is all in "ui".
    stages.start("ui")
    ui_made = {}

    def ui(out, say, rec):   # (None: made, not kept; make_ui says why)
        piece, keep = make_ui(out, say, rec, romfs, dicts, stages, title_rows, pause_tab, charsel_native, forms,
                              game_reader)
        ui_made.update(piece)
        return piece if keep else None

    made_ui = part("ui", ui,
                   {"title_rows": bool(title_rows), "pause_tab": bool(pause_tab), "charsel_native": bool(charsel_native),
                    "data": ui_data_key() if parts_store is not None else None},
                   reads=parts.READS["ui"]) or ui_made
    if not made_ui["charsel_native"]:
        charsel_ui.remove_code_patch(mod_dir)   # (none written by the part: none from an older make either)
    charsel_files, title_files, pause_files, icon_files = (made_ui[k] for k in ("charsel_native", "title_menu",
                                                                                "pause_menu", "form_icons"))
    coop_screen, talk_window, chat_log, form_swap = (made_ui[k] for k in ("coop_screen", "talk_window", "chat_log",
                                                                          "form_swap"))
    minus_tabs = made_ui.get("minus_tabs", False)   # (an older ui part does not say: not promised)
    pick_files = made_ui.get("pick_icons", [])   # (a ui part kept by an older make has no list: none made then)
    hud_icons = made_ui.get("hud_icons", 0)      # (design-trial-hud-icons-0152; an older ui part: none)
    if only is not None:
        stages.end()
        return None

    stages.start("tables")
    if characters:
        # The mod's own rows first, the pack's own over them, then the player's own Link's heaps (as the mod alone).
        mod_ai = character_mod_rows(characters, rel(romfs, ai_path), dicts, ai_rows, log)
        mod_gai = character_mod_rows(characters, rel(romfs, gai_path), dicts, {r["__RowId"]: r for r in gai}, log)
        players = character_player_rows(characters, {**ai_rows, **{r["__RowId"]: r for r in mod_ai}})
        new_ai = mod_ai + new_ai + players
        new_gai = mod_gai + new_gai
        log(f"characters: {len(mod_ai)} ActorInfo and {len(mod_gai)} GameActorInfo rows of {characters['mod']}'s own "
            f"kept; the player's own Link: " + ", ".join(
                f"{r['__RowId']} {_num(r.get('InstanceHeapSize', 0))}/{_num(r.get('PreActorRenderInfoHeapSize', 0))}"
                for r in players))
    ai_new = byml.dumps(upsert_rows(ai, new_ai))
    gai_new = byml.dumps(upsert_rows(gai, new_gai))
    for path, old, new in ((ai_path, ai_old, ai_new), (gai_path, gai_old, gai_new)):
        key = strip_zs(rel(romfs, path))
        size = table.get(key)
        if size is None:
            raise BuildError(f"the size table has no {key}")
        table.set(key, size + max(0, len(new) - len(old)) + PACK_SIZE_MARGIN)
    if characters:
        n = merge_character_table(table, characters, rel(romfs, rs_path), dicts, log)
        log(f"characters: {n} size-table entries from {characters['mod']} (its own table and model files)")
    if voiced:
        # (the game's files through game_reader when given: a .nup build extracts no sound file, character_voices)
        game_raw = game_reader.read if game_reader is not None else (lambda r: read(os.path.join(romfs, *r.split("/"))))
        data = byml.dumps(voiced["doc"])
        write(os.path.join(out_romfs, voiced["rel"]), recompress(dicts, game_raw(voiced["rel"]), data))
        key = strip_zs(voiced["rel"])
        table.set(key, max(table.get(key) or 0, ((len(data) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN))
        log(f"wrote {voiced['rel']} ({characters['mod']}'s with {', '.join(puppet_sound_list(v) for v in VARIANTS)})")
        if voiced.get("cache_entry"):
            # Row 490: the voice set kept from before (voice_cache.py), hard-linked back into the pack.
            for r, size in voice_cache.place(voiced["cache_entry"], out_romfs):
                table.add_new(r, ((size + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
            log(f"put back {len(voiced['cache_entry']['files'])} voice files")
        if voiced.get("files"):
            from . import voices as voice_files   # not "voices": build() has a local of that name
            like = game_raw(f"{voice_files.RESOURCE}/Player_Child.bars.zs")
            cache, written = voiced.get("cache"), []
            for r, data in sorted(voiced["files"].items()):
                if r.endswith(".bars"):
                    path = os.path.join(out_romfs, r + ".zs")
                    write(path, recompress(dicts, like, data, level=VOICE_LEVEL))
                    table.add_new(r, ((len(data) + 0x1F) & ~0x1F) + PACK_SIZE_MARGIN)
                    if cache and r in cache["made"]:
                        written.append((r + ".zs", path, len(data)))
                else:
                    path = os.path.join(out_romfs, r)
                    write(path, data)
                    if cache and r in cache["made"]:
                        written.append((r, path, None))
            log(f"wrote {len(voiced['files'])} voice files")
            if cache:   # (kept right after they are written: a later failing step no longer loses them)
                kept = voice_cache.store(cache["dir"], cache["names"], cache["sources"], cache["dict_sha"],
                                         cache["compress"], cache["inputs"], cache["lists"], written,
                                         cache["seconds"], log)
                voiced["voice_cache"] = "stored" if kept else "failed"
                if kept and cache.get("partial") is not None:   # (row 526: the stopped make's archives are in it now)
                    cache["partial"].discard()
    tag_file = pvp_cursor_tags(romfs, dicts, table, [r["__RowId"] for r in new_ai], log)
    own_list = [p for p in sorted(glob.glob(os.path.join(out_romfs, *EFFECT_LIST_GLOB)))]   # (a skin's: --skin-effects)
    effect_list = element_effect_list(romfs, dicts, table, log, own_list[0] if own_list else None)
    elink_file = weapon_look_elink(romfs, dicts, table, log, effect_list[2] if effect_list else ())
    if elink_file is None:
        effect_list = None   # (nothing would play them: the game loads its own list)
    for path, new in ((ai_path, ai_new), (gai_path, gai_new), *((tag_file,) if tag_file else ()),
                      *((elink_file,) if elink_file else ()),
                      *((effect_list[:2],) if effect_list else ()), (rs_path, table.dumps())):
        r = rel(romfs, path)
        write(os.path.join(out_romfs, r), recompress(dicts, read(path), new))
        log(f"wrote {r}")

    stages.start("maps")
    guards = guard_scenes(romfs, dicts) if seen_by else {}
    quiet_scenes = sorted(guards)
    if seen_by:
        log(f"quiet puppets (no perception) in {len(quiet_scenes)} scenes with stealth guards: {', '.join(quiet_scenes)}")
    manifest = {
        "tool": "tools/puppet_pack",
        "title_id": TITLE_ID,
        "actors": made,
        "shots": shots,
        "impacts": impacts,
        "native_copies": native_copies,
        "native_gear": native_gear,   # design-native-copies-uses-0144 U2: the copies' <item>_CopyGear twins
        **({"forms": forms} if enemy_forms_on else {}),
        "hv": hv_manifest(forms),  # design-hv-setup-menu-0144: read by the game's setup check (PACK CHANGE)
        "tunics": tunic_files,
        "skins": made_puppets["skins"],
        # design-custom-models-0145: the kit's key of the installed models (profile\coop-models) this pack was made
        # with (--models-key; kit-paths.ps1 Get-KitCoopModelsKey): another key makes the pack again. None: not given.
        "models_key": models_key,
        "test_skin": made_puppets["test_skin"],
        "self_tiles": self_tiles,
        "self_dark_tiles": self_dark_tiles,
        "self_files": self_files,
        "look_files": look_files,
        "look_items": look_item_files,
        "blade_items": blade_files,
        "tunics_off": tunics_off,
        "characters": ({"mod": characters["mod"], "numbers": {str(n): characters["numbers"][n] for n in sorted(characters["files"])},
                        "variants": {str(n): characters["files"][n] for n in sorted(characters["files"])},
                        "colours": characters.get("colours"),
                        # row 285: per variant, the mod's AnimationParams its puppets took (retargeted clips), as the
                        # log's "the Player_<v> puppets take ...'s <path> (retargeted clips)" lines; a test reads it
                        "animation_params": made_puppets["animation_params"],
                        **({"barslist": {"file": voices["rel"], "sha256": voices["sha256"], "voices": bool(voiced),
                                         # row 489: did the voice step make the characters' voices, and if not why
                                         # (the kit's pack hint names it unless it is the by-design no-numpy case)
                                         **({"voices_made": bool(voiced["made"]),
                                             **({} if voiced["made"] else {"voices_why": voiced.get("why") or "",
                                                                           "voices_no_numpy": bool(voiced.get("no_numpy"))})}
                                            if voiced else {}),
                                         # row 490: hit | stored | failed | off (no --voice-cache)
                                         "voice_cache": voiced.get("voice_cache", "off") if voiced else "off"}}
                           if voices else {})} if characters else None),
        "test_tunic": test_tunic,
        "sound": sound,
        "effects": effects,
        "footsteps": "player" if player_footsteps or not sound else "puppet",
        # row 707 phase 2: the native copies' own footstep param (add_native_copies own_steps); the module then starts
        # no relayed step name on a shown copy (it steps by itself: one source per step). "player": the old file.
        "native_footsteps": "puppet" if native_copies and sound and not player_footsteps else "player",
        "perception": bool(seen_by),
        "body": bool(any_body),
        "cloth": bool(cloth),
        "quiet_scenes": quiet_scenes,
        "guards": guards,
        "sound_user": sound_user if sound and sound_user else None,
        **({"sound_lists": sound_lists} if sound_lists else {}),   # (no voices: the manifest as before)
        "xlink": "player" if sound and not basic_xlink else "basic",
        "tables": [rel(romfs, p) for p in (ai_path, gai_path, rs_path)],
        **({"tag_table": rel(romfs, tag_file[0])} if tag_file else {}),   # (pvp-cursor: the _Pvp rows' enemy cursor)
        # design-trial-weapon-looks-0144 P1: the ELink2 file with the weapon-look keys (None: the game's own is used)
        "elink2": rel(romfs, elink_file[0]) if elink_file else None,
        "effect_list": rel(romfs, effect_list[0]) if effect_list else None,   # (the element looks' effect files)
        "title_rows": bool(title_rows),  # asked for (--title-rows); title_menu: what was made
        "title_menu": title_files,
        "pause_menu": pause_files,
        "minus_tabs": minus_tabs,   # (the - menu's strip in Common has our tabs: coop_rando.cpp LayoutsWithOurs)
        "coop_screen": coop_screen,   # (co-op's own - menu screen CoopMenu_00 made: coop_menu.py)
        "talk_window": talk_window,   # (co-op's chat window CoopTalk_00 made: coop_talk.py)
        "chat_log": chat_log,   # (co-op's chat log CoopChat_00 made: coop_chat.py)
        "form_swap": form_swap,   # (row 342: the form swap screen CoopFormSwap_00 made: form_swap_ui.py)
        "form_icons": icon_files,   # (row 342: the forms' pictures UI/Tex/Icon/CoopForm_<X>.bntx.zs: form_icons.py)
        # (design-trial-pictures-0145: the Trial cards' pictures made, by name, UI/Tex/Icon/<name>.bntx.zs: pick_icons.py;
        # always present, [] when none was made: the module shows the stand-ins, the kit does not remake for it)
        "pick_icons": pick_files,
        # (design-trial-hud-icons-0152: the Trial HUD's item buttons made, 0 none: the module shows the names line)
        "hud_icons": hud_icons,
        "charsel_native": charsel_files,   # (co-op's own Characters tab: its files; [] with Character Select's own)
        # (row 530: whether the tab was wanted, charsel_native_wanted: the kit makes the pack again when that changes,
        # kit-paths.ps1 Get-PuppetPackHint. [] above is also a tab that could not be made, so the list cannot tell.)
        "charsel_native_wanted": bool(charsel_native),
        "menu_keys": list(ui_pack.MENU_KEYS),   # (the lists above kept aside together: merge_tables, the kit's start)
        "source_sha256": {rel(romfs, p): hashlib.sha256(read(p)).hexdigest()
                          for p in (ai_path, gai_path, rs_path)},
    }
    if lift_param:
        manifest["liftable"] = True  # --puppet-liftable (off: the manifest as before)
        if player_lift:
            # row 419: the real Player_Child (and Player_Adult) is liftable (gated by the module): one entry each
            manifest["player_liftable"] = player_lift
    if clients and not pvp_failed:
        manifest["pvp"] = True  # --puppet-pvp (off, or an auto pack missing a copy: the manifest as before)
    # The "maps" part (parts.py; parts_store: its kept copy is used again while its key holds).
    manifest.update(parts.run("maps", lambda out, say: write_maps(romfs, out, dicts, say), mod_dir,
                              store=parts_store, game=game_key, log=log))
    # design-pack-parts-0144 phase 3: the pack's format (format.json; the kit's plan waits for a make only when the
    # module cannot use the pack in place) and, with a store, what it was assembled from (parts.plan_pack).
    manifest["format"] = parts.pack_format()[0]
    if parts_store is not None:
        manifest["parts"] = dict(parts_store.keys)
        manifest["part_code"] = parts.part_codes()
        manifest["game_key"] = game_key
    manifest["tool_sha256"] = tool_hash()  # the kit compares it with its own tool (Get-PuppetPackHint)
    write(os.path.join(mod_dir, "coop_puppet.json"), json.dumps(manifest, indent=1).encode())
    stages.end()
    return manifest


def load_root(user_dir):
    """The mod load folder the emulator really reads for this user folder.

    The emulator keeps `load_directory` in user/config/qt-config.ini as an
    absolute path. A copied or moved emulator folder keeps the old path, so
    mods written to <user>/load would be ignored. Use the configured folder
    when it is set and exists; otherwise <user>/load.
    """
    default = os.path.join(user_dir, "load")
    ini = os.path.join(user_dir, "config", "qt-config.ini")
    try:
        with open(ini, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return default
    for line in lines:
        key, sep, value = line.partition("=")
        if sep and key.strip() == "load_directory" and value.strip():
            path = os.path.normpath(value.strip())
            if os.path.isdir(path):
                return path
    return default


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--romfs", required=True, help="the game's .nup file, or its extracted romfs folder")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--mod-dir", help="the mod folder to write (its romfs/ is made inside)")
    g.add_argument("--user-dir", help="the emulator's user folder; writes load/<title id>/<mod name>")
    ap.add_argument("--mod-name", default=DEFAULT_MOD_NAME)
    ap.add_argument("--any-version", action="store_true",
                    help=f"accept a dump that is not game data version {dumpcheck.EXPECTED_VERSION}")
    ap.add_argument("--heap", action="append", default=[], metavar="ACTOR=BYTES",
                    help="test switch: set a puppet's InstanceHeapSize, e.g. CoopPuppet_Adult=20000000")
    ap.add_argument("--tunics", default=",".join(tunic.COLORS), metavar="LIST",
                    help="the tunic colours to make puppets of, comma-separated, or 'none' "
                         f"(default: all, {','.join(tunic.COLORS)})")
    ap.add_argument("--test-tunic", metavar="COLOUR",
                    help="give the plain puppets this tunic colour too (a test with a hook that knows no colours)")
    ap.add_argument("--perception", action="store_true",
                    help="the default now: puppets the game's perception sees (enemies go for every player), with "
                         "quiet copies for the stealth guards' scenes (issue 150); kept so older commands still work")
    ap.add_argument("--no-perception", action="store_true",
                    help="puppets no perception sees (enemies go only for each game's own Link; the pack before issue 150)")
    ap.add_argument("--no-cloth", action="store_true",
                    help="puppets without a cloth Physics of their own (the pack before row 313: the cap, hair and "
                         "hood of another player's Link hang as posed)")
    ap.add_argument("--puppet-body", nargs="?", const=True, default=False, choices=[True, "auto"],
                    type=lambda v: "auto" if v == "auto" else v,
                    help="native puppets phase 1 (docs/native-puppets.md): every puppet gets a body of its own "
                         "(Link's shapes and character controller, no sensors). '--puppet-body=auto' (the kit's pack, "
                         "row 317): a puppet whose body cannot be made gets none and is not liftable (a note), never a "
                         "failed pack; the kit's pack passes it")
    ap.add_argument("--puppet-liftable", nargs="?", const=True, default=False, choices=[True, "auto"],
                    type=lambda v: "auto" if v == "auto" else v,
                    help="native puppets phase 3 (docs/native-puppets.md): every puppet (young and adult) gets Ruto's "
                         "LiftableRef, so Link can lift and carry it as Ruto. "
                         "'--puppet-liftable auto' (the kit's pack, row 317): the same, or no lifting (a note) when "
                         "the romfs lacks Ruto's pieces; the kit's pack passes it")
    ap.add_argument("--puppet-carry-seat", action="store_true",
                    help="with --puppet-liftable: the young puppets get the carry seat's RidableRef (add_carry_seat), "
                         "for the carry-seat probe (LICHII_COOP_CARRY_SEAT) only; off: no Ridable on any puppet "
                         "(the seat ride is off, fix-crash-evidence-0144)")
    ap.add_argument("--voice-cache", metavar="DIR",
                    help="row 490: keep the Character Select voices in DIR and put them back while the voice code, the "
                         "characters and the game's sound files are the same (the kit passes <kit>/hookshot/voice-cache; "
                         "without it the voices are made on every pack make)")
    ap.add_argument("--enemy-forms", action="store_true",
                    help="row 342: the enemy forms' actors (enemy_forms.FORMS, CoopForm_<Enemy>: the enemy's own pack "
                         "with its fight planner left out and the player's affiliation). The kit's pack "
                         "passes it (forms on by default in the kit); a hand-built pack without it has no forms")
    ap.add_argument("--puppet-carry", action="store_true",
                    help="with --puppet-liftable: the young puppets' carried pose is Ruto's (asb_carry: an AS root of "
                         "their own and Ruto's animations retargeted onto Link). The kit's pack passes it; "
                         "without it (lift-create-0121: suspected of the young copy's dropped create in 0.13.0 rc1): "
                         "Link's own Eaten")
    ap.add_argument("--puppet-pvp", nargs="?", const=True, default=False, choices=[True, "auto"],
                    type=lambda v: "auto" if v == "auto" else v,
                    help="native puppets phase 4 (docs/native-puppets.md section 5): every puppet gets a _Pvp "
                         "copy (a body with Link's Tgt sensor, his SensorHit/Life/Reaction/Target params, a LockOn "
                         "and AutoAim attention sender), used while PvP is on (the module's glue is on by default). "
                         "'--puppet-pvp=auto' (the kit's pack, row 309): the same, or no _Pvp copies (a note) when "
                         "the romfs lacks a piece; the kit's pack passes it")
    ap.add_argument("--no-effects", action="store_true",
                    help="build the puppets without Link's ELink user (the pack before row 310: no other "
                         "player's effects shown on their puppet)")
    ap.add_argument("--no-sound", action="store_true",
                    help="build the puppets without Link's sounds (the pack before issue 131)")
    ap.add_argument("--seed-trail", action="store_true",
                    help="the default now (issue 198: CoopShotTrail_Seed, the seed copy with the seed's Tail "
                         "trail); kept so older commands still work")
    ap.add_argument("--no-seed-trail", action="store_true",
                    help="build the pack without the seed trail stand-in (the pack before row 8: seed copies "
                         "without a trail)")
    ap.add_argument("--player-footsteps", action="store_true",
                    help="test switch: the puppets keep the player's footstep param (the older pack)")
    ap.add_argument("--sound-user", metavar="NAME",
                    help="test switch: another actor's SLink user for the puppets' sounds, e.g. Enemy_MiddleBoss_DarkLink")
    ap.add_argument("--no-hud", action="store_true",
                    help="do not make the co-op HUD's look (font, hearts, place names)")
    ap.add_argument("--hud-lang", default=hud.DEFAULT_LANG,
                    help="the language of the HUD's place names, e.g. USen, EUen, EUfr")
    ap.add_argument("--basic-xlink", action="store_true",
                    help="test switch: the puppets get the shared ActorBasic XLink param (the older pack)")
    ap.add_argument("--title-rows", action="store_true",
                    help="Hookshot's game: Host, Join and Co-op Settings as rows of the title (title_menu.py)")
    ap.add_argument("--pause-tab", action="store_true",
                    help="Hookshot's game: the pause menu's Multiplayer tab and page (pause_menu.py; patch 0030's module)")
    ap.add_argument("--skin", action="append", default=[], metavar="ID=FOLDER",
                    help="a character model mod (its folder, holding romfs) to make puppets of, "
                         "CoopPuppet_<age>_Skin_<ID> (skin.py); may be given more than once")
    ap.add_argument("--skin-effects", action="store_true",
                    help="the --skin mods' own copies of the game's effect files (Effect/, ELink2/: a recoloured "
                         "sword glow) go into the pack as they are. This changes every Master Sword in your game "
                         "(and every sword with that effect), worn or not, solo too")
    ap.add_argument("--models-key", metavar="KEY",
                    help="the kit's key of the installed models given as --skin (written into coop_puppet.json "
                         "\"models_key\": a pack made with another key is made again)")
    ap.add_argument("--test-skin", metavar="ID",
                    help="test switch: every puppet wears the --skin of this id (a hook that knows no skins)")
    ap.add_argument("--look-copies", type=int, default=look_items.COPIES, metavar="N",
                    help="how many players' puppets wear gear colours of their own (look_items.py, a pool of "
                         f"copies; 0 to {look_items.MAX_COPIES}, 0: none)")
    ap.add_argument("--blade-copies", type=int, default=look_items.BLADE_COPIES, metavar="N",
                    help="copies of each sword per player number, so every puppet's blade is its own "
                         "(look_items.is_wearer_item; 0: none, puppets wear the game's items)")
    ap.add_argument("--no-characters", action="store_true",
                    help="no puppets for the characters of an installed Character Select mod (find_characters)")
    ap.add_argument("--parts-store", metavar="DIR",
                    help="keep each part of the pack here and use it again while its key holds (parts.py; "
                         "without it every part is made)")
    ap.add_argument("--repair", action="store_true",
                    help="empty the --parts-store first: every part is made again (Start Squadala.bat -Repair)")
    ap.add_argument("--plan", action="store_true",
                    help="make nothing: print what a make of the pack in --mod-dir would be, as JSON (parts.plan_pack: "
                         "answer none / refresh / wait, the parts made again, about how many seconds)")
    ap.add_argument("--lock", metavar="FILE",
                    help="hold FILE locked while the make runs and say in it how it ended (parts.MakeLock: a make the "
                         "kit started beside the game)")
    ap.add_argument("--background", action="store_true",
                    help="run at below-normal priority (a make the kit started beside the game; its job processes too)")
    ap.add_argument("--out", metavar="FILE", help="this make's output lines into FILE (a make with no console of its own)")
    ap.add_argument("--err", metavar="FILE", help="its error lines into FILE")
    a = ap.parse_args(argv)
    _redirect(a.out, 1, "stdout")
    _redirect(a.err, 2, "stderr")
    if a.background:
        _below_normal()
    if a.plan:
        return _main_plan(a)
    if a.lock:
        try:
            lock = parts.MakeLock(a.lock, a.mod_dir or a.user_dir)
        except parts.LockHeld:
            print(f"error: another make of the puppet pack is running (it holds {a.lock})", file=sys.stderr)
            return 3
        code = 1
        try:
            code = _main_make(a)
            return code
        finally:
            lock.close(code == 0)
    return _main_make(a)


def _redirect(path, fd, name):
    """Output descriptor fd (1 or 2) into path, at the OS level, so the job processes the make starts write there too."""
    if not path:
        return
    getattr(sys, name).flush()
    f = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_BINARY", 0), 0o644)
    os.dup2(f, fd)
    os.close(f)
    setattr(sys, name, open(fd, "w", encoding="utf-8", errors="replace", buffering=1, closefd=False))


def _below_normal():
    """This process (and the job processes it starts later) at below-normal priority: Windows hands a child a parent's
    BELOW_NORMAL class; elsewhere nice 10. A refusal is ignored (the make runs as it is)."""
    try:
        if os.name == "nt":
            import ctypes
            k = ctypes.windll.kernel32
            k.SetPriorityClass(k.GetCurrentProcess(), 0x4000)   # BELOW_NORMAL_PRIORITY_CLASS
        else:
            os.nice(10)
    except (OSError, AttributeError):
        pass


def _main_plan(a):
    """--plan: one line of JSON (parts.plan_pack) for the pack in --mod-dir; the game's file only by its key."""
    if not a.mod_dir:
        print("error: --plan needs --mod-dir (the pack in place)", file=sys.stderr)
        return 2
    game = parts.game_key(a.romfs) if os.path.exists(a.romfs) else None
    print(json.dumps(parts.plan_pack(a.mod_dir, game, a.parts_store, tool_hash())))
    return 0


def _main_make(a):
    if a.repair and a.parts_store and os.path.isdir(a.parts_store):
        shutil.rmtree(a.parts_store, ignore_errors=True)
        print(f"repair: every kept part removed ({a.parts_store}); all are made again")
    from_nup = os.path.isfile(a.romfs) and nup.is_nup(a.romfs)
    if from_nup:
        problems = dumpcheck.check_nup(a.romfs, a.any_version)
    else:
        a.romfs = dumpcheck.resolve(a.romfs)
        problems = dumpcheck.check_romfs(a.romfs, a.any_version)
    if problems:
        for p in problems:
            print(f"error: {p}", file=sys.stderr)
        return 1
    a.game_key = parts.game_key(a.romfs) if a.parts_store else None
    if from_nup:
        # Only the files the build reads, into a temporary RomFS folder: the pack's sources, and
        # the scene files dungeon_rooms reads for coop_rooms.txt (Banc/<scene>/*.bcett.byml.zs;
        # without them a .nup gave an empty room table).
        tmp = tempfile.mkdtemp(prefix="coop-puppet-")
        try:
            stages = StageClock()
            stages.start("extract")
            with nup.Nup(a.romfs) as n:
                extract_nup(n, tmp, menus=bool(a.title_rows or a.pause_tab))
            stages.end()
            print(f"read the game files from {a.romfs}")
            with nup.Nup(a.romfs) as n:
                return _main_build(a, tmp, hud.NupReader(n))
        except nup.NupError as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    return _main_build(a, a.romfs, hud.DirReader(a.romfs))


def _reader_has(reader, path):
    """Whether a hud reader's RomFS has exactly this file (no pattern: a name with `[` or `*` is a name)."""
    d, _, name = path.rpartition("/")
    return name in reader.files(d)


def _main_build(a, romfs, hud_reader=None):
    if a.mod_dir:
        mod_dir = a.mod_dir
    else:
        root = load_root(a.user_dir)
        if os.path.normcase(root) != os.path.normcase(os.path.join(a.user_dir, "load")):
            print(f"note: the emulator's settings load mods from {root}")
        mod_dir = os.path.join(root, TITLE_ID, a.mod_name)
    heaps = {}
    for h in a.heap:
        name, sep, size = h.partition("=")
        if not sep or name not in (puppet_name(v) for v in VARIANTS) or not size.isdigit():
            print(f"error: --heap {h}: want CoopPuppet_Child=BYTES or CoopPuppet_Adult=BYTES", file=sys.stderr)
            return 2
        heaps[name] = int(size)
    skins = []
    for sk in a.skin:
        sid, sep, folder = sk.partition("=")
        if not sep or not sid or not folder:
            print(f"error: --skin {sk}: want ID=FOLDER", file=sys.stderr)
            return 2
        skins.append((sid, folder))
    # On any failure (an error line, or an exception) every pack file the game cannot read is removed again
    # (longpath.drop_long): PowerShell 5.1 cannot, and the kit then puts the pack from before back (review-fix-longpath-437).
    done = False
    try:
        code = _main_build_run(a, romfs, hud_reader, mod_dir, heaps, skins)
        done = code == 0
        return code
    finally:
        if not done:
            longpath.drop_long(mod_dir)


# Phase 5 (design-pack-parts-0144): the parts made in a second process beside the make's own, on a make with a store.
# They read no other part's piece but "characters" (made first, here): "actors-small" (its flags are the make's own) and
# "ui" (it reads the characters and actors-small keys and the forms). Their size-table entries are checked on the replay
# (parts.Recorder): one that read an entry an earlier part set here is made again here, never used wrong.
SIDE_PARTS = ("actors-small", "ui")


class _Skipped(dict):
    """A part the side process does not make: every key reads as empty."""

    def __missing__(self, key):
        return {}


def _side_parts(romfs, game, store_root, game_key, kwargs):
    """build() in the side process: SIDE_PARTS only, into a folder thrown away (the store keeps them). game: the .nup or
    the romfs folder (for its reader). Its lines are not said: the make's process says each part's kept lines on the
    reuse."""
    lines = []

    def say(*args):
        lines.append(" ".join(str(x) for x in args))

    out = tempfile.mkdtemp(prefix="coop-side-")
    try:
        def go(reader):
            build(romfs, out, log=say, parts_store=parts.Store(store_root, log=say), game_key=game_key, only=SIDE_PARTS,
                  game_has=(lambda path: _reader_has(reader, path)) if reader is not None else None,
                  game_read=reader.read if reader is not None else None, game_reader=reader,
                  stages=StageClock(say), **kwargs)

        if os.path.isfile(game) and nup.is_nup(game):
            with nup.Nup(game) as n:
                go(hud.NupReader(n))
        else:
            go(hud.DirReader(game))
    finally:
        shutil.rmtree(out, ignore_errors=True)
    return len(lines)


def _start_side(a, romfs, kwargs):
    """Starts _side_parts in one more process; -> a wait function for build(), or None (PUPPET_PACK_JOBS of 2 or less, one
    CPU, or no process could be started: they are made here, in turn, as before)."""
    want = os.environ.get("PUPPET_PACK_JOBS", "").strip()
    if (want.isdigit() and int(want) <= 2) or (os.cpu_count() or 1) < 2:
        return None
    try:
        from concurrent.futures import ProcessPoolExecutor
        pool = ProcessPoolExecutor(max_workers=1)
        job = pool.submit(_side_parts, romfs, a.romfs, a.parts_store, a.game_key, kwargs)
    except Exception as e:   # (ImportError, OSError, a pickling error)
        print(f"side parts: made here, in turn ({e.__class__.__name__}: {e})")
        return None
    print(f"side parts: {', '.join(SIDE_PARTS)} made in a process of their own beside the rest")

    def wait():
        t = time.monotonic()
        try:
            job.result()
        except Exception as e:   # (it died, or its make raised: the parts are made here)
            print(f"side parts: their process failed ({e.__class__.__name__}: {e}); made here")
        finally:
            pool.shutdown(wait=True, cancel_futures=True)
        print(f"side parts: waited {time.monotonic() - t:.1f} s for them")
    return wait


def _hud_beside(game, mod_dir, store_root, game_key, lang):
    """The hud part in a process of its own, beside build() (design-pack-parts-0144 phase 5: it reads the game through
    its own reader and writes only its own folder; no size-table entry, no row). game: the .nup or the romfs folder.
    -> its log lines (said by the make's process once both are done)."""
    lines = []

    def say(*args):
        lines.append(" ".join(str(x) for x in args))

    store = parts.Store(store_root, log=say) if store_root else None
    clock = StageClock(say)
    clock.start("hud")

    def run(reader):
        parts.run("hud", lambda out, s: {} if _build_hud(reader, out, lang, s) else None, mod_dir, store=store,
                  game=game_key, flags={"lang": lang}, log=say)

    if os.path.isfile(game) and nup.is_nup(game):
        with nup.Nup(game) as n:
            run(hud.NupReader(n))
    else:
        run(hud.DirReader(game))
    clock.end()
    return lines


def _start_hud_beside(a, mod_dir):
    """A future of _hud_beside in one more process, or None (PUPPET_PACK_JOBS=1, or no process could be started: the
    hud is then made after the rest, as before)."""
    want = os.environ.get("PUPPET_PACK_JOBS", "").strip()
    if want.isdigit() and int(want) <= 1:
        return None
    try:
        from concurrent.futures import ProcessPoolExecutor
        pool = ProcessPoolExecutor(max_workers=1)
        job = pool.submit(_hud_beside, a.romfs, mod_dir, a.parts_store, a.game_key, a.hud_lang)
        job.pool = pool
        return job
    except Exception as e:   # (ImportError, OSError, a pickling error: the hud is made in this process instead)
        print(f"hud: made after the rest ({e.__class__.__name__}: {e})")
        return None


def _finish_hud_beside(job, wait=True):
    """Its lines said; True when the hud was made there. A process that failed (it died, or the make raised) says one
    line and returns False: the caller makes the hud in this process, as before."""
    try:
        for line in job.result() if wait else ():
            print(line)
        return wait
    except Exception as e:
        print(f"hud: its own process failed ({e.__class__.__name__}: {e}); made here")
        return False
    finally:
        job.pool.shutdown(wait=True, cancel_futures=True)


def _main_build_run(a, romfs, hud_reader, mod_dir, heaps, skins):
    store = parts.Store(a.parts_store) if a.parts_store else None
    want_hud = hud_reader is not None and not a.no_hud
    # Phase 5 (design-pack-parts-0144): the hud (13% of a first make) is made in a process of its own beside the rest.
    hud_job = _start_hud_beside(a, mod_dir) if want_hud else None
    made = False
    try:
        tunics = [] if a.tunics.strip().lower() == "none" else [c.strip() for c in a.tunics.split(",") if c.strip()]
        # (every value but the game's reader and the store: the side process takes the same, _start_side)
        kwargs = dict(heaps=heaps, sound=not a.no_sound, effects=not a.no_effects,
                      player_footsteps=a.player_footsteps,
                      sound_user=a.sound_user, tunics=tunics, test_tunic=a.test_tunic,
                      stand_in_effects=not a.no_seed_trail, basic_xlink=a.basic_xlink,
                      title_rows=a.title_rows, pause_tab=a.pause_tab,
                      look_copies=max(0, min(a.look_copies, look_items.MAX_COPIES)),
                      perception=not a.no_perception,
                      blade_copies=max(0, min(a.blade_copies, look_items.BLADE_COPIES)), skins=skins,
                      test_skin=a.test_skin, skin_effects=a.skin_effects, models_key=a.models_key,
                      body=a.puppet_body, cloth=not a.no_cloth, liftable=a.puppet_liftable, pvp=a.puppet_pvp,
                      carry=a.puppet_carry, carry_seat=a.puppet_carry_seat,
                      enemy_forms_on=a.enemy_forms, voice_cache_dir=a.voice_cache,
                      characters=None if a.no_characters else find_characters(mod_dir),
                      charsel_native=charsel_native_wanted(mod_dir))
        build(romfs, mod_dir, game_has=(lambda path: _reader_has(hud_reader, path)) if hud_reader is not None else None,
              game_read=hud_reader.read if hud_reader is not None else None, game_reader=hud_reader,
              parts_store=store, game_key=a.game_key,
              side=(lambda: _start_side(a, romfs, kwargs)) if store is not None else None, **kwargs)
        made = True
    except BuildError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    except zs.ZsError as e:  # a romfs file that does not decompress: the dump is damaged, not the tool
        print(f"error: a game file does not decompress ({e}); dump the game again", file=sys.stderr)
        return 1
    except OSError as e:  # (player row 437: a plain line, not a traceback; with what to do when the folder is too deep)
        print(f"error: {_os_error_text(e)}", file=sys.stderr)
        return 1
    finally:
        if hud_job is not None and not made:   # (the make failed: the hud's process ends before the kit goes on)
            _finish_hud_beside(hud_job, wait=False)
    if want_hud and not (hud_job is not None and _finish_hud_beside(hud_job)):
        stages = StageClock()
        stages.start("hud")
        parts.run("hud", lambda out, say: {} if _build_hud(hud_reader, out, a.hud_lang, say) else None, mod_dir, store=store, game=a.game_key, flags={"lang": a.hud_lang})
        stages.end()
    deep = longpath.long_files(mod_dir)
    if deep:
        # (Longshot reads no mod file past longpath.GAME_MAX: a pack with one would miss it in game. Not done: the kit
        # keeps the pack from before, and says the line below)
        print(f"error: {len(deep)} file(s) of the puppet pack cannot be read by the game: "
              f"{longpath.move_hint(deep[0])}", file=sys.stderr)
        return 1
    print(f"done: {mod_dir}")
    return 0


def _os_error_text(e):
    """An OSError as a player reads it: what failed on which file, and when the file's path is past what Windows
    takes (longpath.GAME_MAX), that the Squadala folder is too deep and where to move it."""
    name = longpath.plain(e.filename) if isinstance(e.filename, str) else None
    text = f"{e.strerror or e} ({name})" if name else str(e)
    hint = longpath.move_hint(name, windows=longpath.WINDOWS) if name else ""
    return f"the puppet pack could not be written: {text}" + (f"; {hint}" if hint else "")


def _build_hud(reader, pack_dir, lang, log=print):
    """The co-op HUD's font, hearts and place names (hud.py). A failure here does not fail
    the puppets: the co-op window then keeps its plain look. True when made (the "hud" part is then kept)."""
    try:
        hud.build(reader, os.path.join(pack_dir, hud.HUD_DIR), lang, log)   # (HUD_DIR here: in the part's key)
    except (hud.HudError, nup.NupError, OSError, ValueError, KeyError) as e:
        log(f"note: the co-op HUD's game look was not made ({e}); co-op still works, "
            "with plain text.")
        return False
    return True


def write_maps(romfs, out_dir, dicts, log=print):
    """The "maps" part (parts.py): coop_rooms.txt, coop_maps.txt and the talk marks; their coop_puppet.json lines."""
    piece = {}
    scenes, rooms, points = dungeon_rooms.write_table(romfs, os.path.join(out_dir, "coop_rooms.txt"), dicts)
    log(f"coop_rooms.txt: {points} placements in {rooms} rooms of {scenes} dungeons")
    piece["rooms"] = {"scenes": scenes, "rooms": rooms, "placements": points}
    maps = map_captures.write_table(romfs, os.path.join(out_dir, "coop_maps.txt"))
    log(f"coop_maps.txt: {maps} maps (players on the minimap and the pause map)")
    piece["maps"] = maps
    # Row 341: the typing / talking / muted marks the game's own font can draw (talk_marks.py); the module shows a
    # mark only when it is listed here (none: the words of before).
    try:
        piece["talk_marks"] = talk_marks.marks(romfs, dicts)
    except (ValueError, KeyError, IndexError, OSError, struct.error) as e:   # a font not read: no marks
        log(f"talk marks: the game's fonts not read ({e})")
        piece["talk_marks"] = []
    log(f"talk marks: {', '.join(piece['talk_marks']) or 'none (the font has none of them)'}")
    return piece


if __name__ == "__main__":
    sys.exit(main())
