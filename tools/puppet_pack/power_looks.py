"""Trial of Courage power looks (design-trial-powers-0152 P1a): the keys the pack adds to Link's own ELink users, one
picture a power, so a timed power shows the same on land and in water, as a child and as an adult, on the player and on
the other players' figure of them. The game's own keys the powers first used are bound to Link's state (a splash that
needs water, a ground wave only the adult has, a spin ring that needs a turning sword).

A key is a blend container (every leaf plays together) of 1-3 leaves; each leaf is one emitter set of the game's
always-loaded effect file (Effect/static.*.vsetb.byml: no effect file, model or texture is added) with fixed values: no
condition, no switch, no property, no pause group, no delay. Bones, matrices and turns are those of the game's own
leaves of the same set, named in the comments. Sizes are first values, tuned on screenshots of a game.
"""
from . import elink
from .weapon_looks import BITFLAG

KEY = "Coop_Power_%s"
BIG = "_Big"   # (the key a power starts from level 4 on, for a power with two sizes)
USERS = ("Player", "Player_Adult")
FLAGS_NAYRU = 0x0500003f   # (the BitFlag ResParam of the game's own NayruTrigger_01_L / _R leaves)


class Leaf:
    """One leaf: the static set, the bone it sits on (None: the actor's root, at the feet), its size for (the child,
    the adult) at a key size of 1, and its fixed params (a tuple value: (child, adult)). own: a size of its own, the
    same in the key's every size."""

    def __init__(self, eset, bone=None, size=(1.0, 1.0), params=None, own=False, flags=BITFLAG):
        self.eset, self.bone, self.size, self.own, self.flags = eset, bone, size, own, flags
        self.params = dict(params or {})


SMOKE = (1.0, 1.35)   # (the game's own sizes of Link's landing and rolling smoke)
WAVE = Leaf("Wpn_Hammer_ShockWave_00", params={"Matrix": 0})   # ShockWave_Ground (the adult's own)

# Name -> (the key's sizes: normal, or normal and Big; its leaves).
POWERS = {
    # Megaton Tremor, Mountain Roar, Ward Breaker: the hammer's ground wave and JumpAttack's landing smoke.
    "Quake": ((1.0, 1.6), [WAVE, Leaf("Ply_JumpAttackLand_Smoke_00", size=SMOKE, params={"Matrix": 0})]),
    # Storm Call, Thunderclap: Condition_ElectricShock's body and ground sparks, the light arrow's burst.
    "Storm": ((1.2, 2.0), [
        Leaf("Ply_ElectricShock_00", "Spine_1", (0.7, 0.9), {"Matrix": 2, "ModelAlphaLink": 1}),
        Leaf("Ply_ElectricShock_09", "Skl_Root", (1.0, 1.3), {"Matrix": 2, "PositionY": -0.1, "PositionZ": -0.1}),
        Leaf("Wpn_ItemArrowLight_ShootEnd_00", "Spine_1", params={"Matrix": 0})]),
    # Frost Nova, Avalanche: the ice arrow's burst and its cold smoke, at the feet.
    "Frost": ((1.5, 2.5), [Leaf("Wpn_ItemArrowIce_ShootEnd_01", params={"Matrix": 0}),
                           Leaf("Wpn_Arrow_Ice_Disappear_00", params={"Matrix": 0})]),
    # Fire Trail, Blazing Stride: Chemical_Fire's foot leaf (左足), at both feet.
    "FireFeet": ((0.5, 0.8), [
        Leaf("Ply_Fire_Burn_S_00", "Toe_L", params={"Matrix": 6, "PositionX": 0.05, "ModelAlphaLink": 1}),
        Leaf("Ply_Fire_Burn_S_00", "Toe_R", params={"Matrix": 6, "PositionX": -0.05, "ModelAlphaLink": 1})]),
    # Spin Tempest: RotationCut_ChargeFull's ring and light, with no sword and no turn asked for.
    "Spin": ((1.0, 1.7), [Leaf("Ply_Attack_Rotation_01", params={"Matrix": 2, "PositionY": (0.75, 1.0)}),
                          Leaf("Ply_Attack_Rotation_Light_01", params={"Matrix": 2, "PositionY": (0.75, 1.0)})]),
    # Sunburst: the light arrow's burst at the chest (its dome is a thing of its own).
    "Sun": ((1.5,), [Leaf("Wpn_ItemArrowLight_ShootEnd_00", "Spine_1", params={"Matrix": 0})]),
    # Iron Hide: the shield's own block spark (ガード_ハイリアの盾 of the child), at the chest.
    "Block": ((1.0,), [Leaf("RctHit_Ineffective_Guard_Player_00", "Spine_2",
                            params={"PositionY": -0.1, "RotationZ": 3.316})]),
    # Goron Tumble: the roll's smoke in the game's own size and a small ground wave.
    "Tumble": ((0.6,), [Leaf("Ply_Rolling_Smoke_00", size=SMOKE, params={"Matrix": 2}, own=True), WAVE]),
    # The guard rows' lasting aura: Nayru's Love's glow at both hands (NayruTrigger_01_L / _R, no wait), never the ward's
    # crystal. A one-shot: the module starts it again and again.
    "GuardHands": ((0.6,), [
        Leaf("Ply_Magic_NayruLove_Trigger_01", "Weapon_L", (1.0, 1.5), {"Matrix": 2}, flags=FLAGS_NAYRU),
        Leaf("Ply_Magic_NayruLove_Trigger_01", "Weapon_R", (1.0, 1.5), {"Matrix": 2}, flags=FLAGS_NAYRU)]),
}


def leaf_params(leaf, user, size):
    """The leaf asset params {param define name: value} of a Leaf on a Link user in a key of this size."""
    age = USERS.index(user)
    out = {"RuntimeAssetName": leaf.eset}
    if leaf.bone:
        out["Bone"] = leaf.bone
    out["Scale"] = round(leaf.size[age] * (1.0 if leaf.own else size), 4)
    out["BitFlag"] = elink.Raw(leaf.flags)
    for k, v in leaf.params.items():
        out[k] = v[age] if isinstance(v, tuple) else v
    return out


def table():
    """{Link user: {key: [leaf params]}}: the same keys on both users."""
    return {user: {KEY % name + tail: [leaf_params(lf, user, size) for lf in leaves]
                   for name, (sizes, leaves) in POWERS.items() for size, tail in zip(sizes, ("", BIG))}
            for user in USERS}


def sets():
    return sorted({lf.eset for _, leaves in POWERS.values() for lf in leaves})


def apply(e, static_sets=None, log=print):
    """Adds every key of table() to the ELink e (an elink.ELink). static_sets: the always-loaded file's set names; a
    set not in it is a hard error, raised before e is touched. A user the game lacks is skipped with a line. Returns
    [(user, key)] added."""
    if static_sets is not None:
        missing = [s for s in sets() if s not in static_sets]
        if missing:
            raise elink.ELinkError("power looks: not in the static effect file: " + ", ".join(missing))
    added = []
    for user, keys in table().items():
        try:
            e.user(user)
        except KeyError:
            log(f"power looks: no ELink user {user} in this game: its powers show no look from the pack")
            continue
        for key, leaves in keys.items():
            e.add_blend_key(user, key, leaves)
            added.append((user, key))
    return added
