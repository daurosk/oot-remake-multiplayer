"""The spirit's fairy for Heroes and Villains (docs/heroes-villains.md, "The spirit: a fairy"): `CoopSpiritFairy`, the
game's own healing fairy (`Obj_Fairy`) kept to its model, animation, effects and sounds, with nothing to touch.
Made at run time from the player's own game; nothing of it is committed.
"""
from . import byml

SPIRIT_NAME = "CoopSpiritFairy"
SPIRIT_SOURCE = "Obj_Fairy"
# ActorParam components taken out: no Z-target, talk, pickup or bottle, no hit either way, no body, no AI, unseen by
# enemies, never in the save. One the source does not have is fine.
SPIRIT_DROP_COMPONENTS = (
    "AttentionSenderRef", "TargetRef", "CaptureRef", "PouchContentRef", "SensorHitRef", "PhysicsRef", "BSARef",
    "PerceptionEmitterRef", "PerceptionReceiverRef", "ActorGameDataSetting", "GameLifeConditionRef",
)


def make_spirit_fairy(members, flatten, actor_param_path):
    """{member path: bytes} of the spirit's pack from Obj_Fairy's pack `members`: every file of it, its ActorParam
    (its `$parent` merged in) under the spirit's name without SPIRIT_DROP_COMPONENTS."""
    src_ap = actor_param_path(SPIRIT_SOURCE)
    if src_ap not in members:
        raise ValueError(f"{SPIRIT_SOURCE} has no ActorParam")
    comps = {k: v for k, v in flatten(members, SPIRIT_SOURCE).items() if k not in SPIRIT_DROP_COMPONENTS}
    out = {k: v for k, v in members.items() if k != src_ap}
    out[actor_param_path(SPIRIT_NAME)] = byml.dumps({"Components": comps})
    return out


def check_spirit(files, actor_param_path):
    """Raise ValueError if the spirit's `files` still holds a SPIRIT_DROP_COMPONENTS component."""
    comps = (byml.loads(files[actor_param_path(SPIRIT_NAME)]) or {}).get("Components") or {}
    left = [k for k in SPIRIT_DROP_COMPONENTS if k in comps]
    if left:
        raise ValueError(f"{SPIRIT_NAME} keeps {', '.join(left)}")
