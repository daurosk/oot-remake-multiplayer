"""Trial of Courage weapon looks (design-trial-weapon-looks-0144, phase 1): the keys the pack adds to the weapons' own
ELink users, so a weapon with an element upgrade can wear it (the module starts `Coop_Look_<Element>` on the drawn
piece's user, as the game starts the Deku Stick's own `Chemical_Fire`). Phase 4 (+ addendum noelem): every held
piece of design 4.5, and Coop_Look_Edge / Coop_Look_Powder for the rows with no element. Also the upgrade aura's
lasting keys on Link's own users (design-trial-upgrade-aura-0144 P4, AURAS below).

Every set named here is in an always-loaded effect file: the game's own (Effect/static.*.vsetb.byml) or one of
ELEMENT_FILES, game files the pack adds to the list the game loads at its start (build.element_effect_list:
EffectFileInfo StaticEsetb). No file, model or texture of ours is in it. A key is a blend container (every leaf plays
together); each leaf is one emitter set on the weapon model's `Skl_Root` (the bone the Master Sword's own blade glow,
`覚醒_常時_抜刀`, uses), pushed along the blade (+Z, as the Master Sword's own SpearAttack / demo sets are) by a share
of the blade's length. Lengths, shares and scales are first values, tuned on the owner's shots (design N3).

The element themes (THEMES: which set shows an element, its size, its three places along a blade) are from
theprojectnavi's element effects kit (GPL-3.0-or-later, 2026-12), used with permission; the keys and the loading are ours.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
from . import elink

KEY = "Coop_Look_%s"
ELEMENTS = ("Frost", "Flame", "Storm")
# design-trial-weapon-looks-noelem-0144 A2: a piece with a SCALE row (hits harder) wears Edge, a MAKE row (sets off a
# blast) Powder; one shared look per kind (owner Q4 yes).
KINDS = ELEMENTS + ("Edge", "Powder")
BONE = "Skl_Root"
BITFLAG = 0x05000004   # (the BitFlag ResParam 9,992 of the game's 10,366 assets carry)


class Piece:
    """A held piece's ELink user: the bone its looks sit on (None: the actor's root, as the game's own Hookshot
    assets), the length of its blade / shaft along +Z from that bone (0: every leaf on the bone), a scale on every
    leaf, and the kinds of look it wears (exactly those an item row of the arsenal gives it: test_elink.py).
    looks: this user's own look for a kind, in place of LOOKS (phase 5: a bomb already shows its fuse): a theme's name,
    or a list of sets, which may carry a fourth item, leaf params laid over the ones leaves() makes.
    tip: the blade's end from that bone, for a theme's three places (0: a theme is one leaf, as on the boomerang)."""

    def __init__(self, bone, length, scale, kinds, looks=None, tip=0.0):
        self.bone, self.length, self.scale, self.kinds = bone, length, scale, tuple(kinds)
        self.looks = dict(looks or {})
        self.tip = tip


ALL = KINDS
# Element -> (set, size, leaf params). The game's own sets: the electricity a Bari wears, the core of Din's Fire, the ice
# and light arrows' cores, the Farore's Wind marker. Sizes in the kit: storm 0.32, nature 0.19, the others 0.48; its flame is also 1.85 times as tall, and a key has one scale: 0.59 is the same
# volume. Matrix 6 (as the stick's own fire): the place follows the blade, the effect stays upright.
# Water: the kit's bubbles are the Octorok's (Enemy_Octorok, 5 MB with its textures); the always-loaded bubbles are the
# nearest, with the water that drips off a wet Link (the Tide aura's set) as they may only show under water.
# No shadow: the kit's set (Dark Link's aura) is a single burst it starts again and again; a key is started once.
UPRIGHT = {"Matrix": 6}
THEMES = {
    "storm": [("Enm_Bari_Electric_Wear_01", 0.32, UPRIGHT)],
    "fire": [("Obj_DinFire_Burn_Core_01", 0.59, UPRIGHT)],
    "ice": [("Obj_Magic_Item_Arrow_Ice_Core_00", 0.48, UPRIGHT)],
    "light": [("Obj_Magic_Item_Arrow_Light_Glow_00", 0.48, UPRIGHT)],
    "nature": [("Ply_Magic_FaroreWind_Marker_02", 0.19, UPRIGHT)],
    "water": [("Ply_Bubble_Always_00", 0.48, UPRIGHT), ("Ply_Wet_Shoulder", 0.48, {"Matrix": 6, "EmissionRate": 1.0})],
}
# The effect files that hold them; the game loads these only with their own actor (Effect/<name>.*.vsetb.byml).
ELEMENT_FILES = ("Enemy_Bari", "Item_DinFire", "Item_Arrow_Ice", "Item_Arrow_Light", "FaroreWindWarpPoint")
# A theme's places on a blade: GRIP + (tip - GRIP) * share.
GRIP = 0.16
BLADE_SHARES = (0.05, 0.5, 0.95)
# Weapon user -> Piece. Bones and lengths read from the game's models (Model/<project>.bfres.zs skeletons) and the
# users' own assets (ELink2): swords, stick, hammer and shields have Skl_Root (the stick's tip Effect_0 is +0.48 Z
# from it, where its own fire sits); the hammer's Skl_Root is its head (+0.555 Z from Root); the boomerang's own trail
# sits on Bind_A, the slingshot has Skl_Root (its seed point Ph_DekuSeed_1 is the game's Shoot bone); the Hookshot's
# assets name no bone. First values, tuned on the owner's shots (design N3, P4 "a model's root sits badly").
PIECES = {
    "Weapon_Sword_Kokiri": Piece(BONE, 0.45, 1.0, ALL, looks={"Edge": "nature"}, tip=0.47),
    "Weapon_Sword_Master": Piece(BONE, 0.8, 1.0, ALL, looks={"Edge": "light"}, tip=0.96),
    "Weapon_Sword_Biggoron": Piece(BONE, 1.1, 1.0, ALL, tip=1.32),
    "Weapon_Sword_Giant": Piece(BONE, 1.1, 1.0, ALL, tip=1.32),
    "Weapon_Sword_BrokenGiant": Piece(BONE, 0.45, 1.0, ALL, tip=0.47),
    "Item_Hammer": Piece(BONE, 0.0, 1.0, ALL),
    "Item_DekuStick": Piece(BONE, 0.48, 0.8, ("Frost", "Edge", "Powder"), tip=0.48),   # (its flame: its own Chemical_Fire)
    "Weapon_Shield_Deku": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Weapon_Shield_Hylian": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Weapon_Shield_Mirror": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Item_Boomerang": Piece("Bind_A", 0.0, 1.0, ("Frost", "Flame", "Storm", "Edge"), looks={"Edge": "water"}),
    "Weapon_Range_Hookshot": Piece(None, 0.0, 0.6, ("Frost", "Storm", "Powder")),
    "Weapon_Range_SlingShot": Piece(BONE, 0.0, 0.6, ("Frost", "Storm", "Edge", "Powder")),
}
# Phase 5 (design 4.5 + addendum A3): the things thrown or shot, on their OWN users (ActorInfo ELinkUserName, romfs
# lane1-A): NormalArrow (every arrow), Shootable_DekuSeed, Item_Bomb, Item_Bombchu, ExpandLightField (Link's
# Item_DekuNut: design N5), Shootable_Hook (the hookshot's and the longshot's tip: not the held piece, N4; the thrown
# boomerang is Weapon_Boomerang, user Item_Boomerang, above: its keys fly with it). Their assets name no bone of
# ours: every leaf on the actor's root (None), small. A thing is dressed once as it is made (coop_weapon_look.h
# ShotLooks); the bomb's fuse is already there, so its Powder is the bombchu's trail sparks (addendum A2), and the
# bombchu's Powder the fuse's first set.
SHOTS = {
    "NormalArrow": Piece(None, 0.0, 0.5, ("Frost", "Storm", "Edge", "Powder")),
    "Shootable_DekuSeed": Piece(None, 0.0, 0.4, ("Frost", "Storm", "Edge", "Powder")),
    "Item_Bomb": Piece(None, 0.0, 0.8, ("Frost", "Flame", "Edge", "Powder"),
                       looks={"Powder": [("Wpn_Trail_Bombchu_00", 0.0, 1.0)]}),
    "Item_Bombchu": Piece(None, 0.0, 0.8, ("Frost", "Edge", "Powder"),
                          looks={"Powder": [("Wpn_Bomb_Lit_Start_01", 0.0, 1.0)]}),
    "ExpandLightField": Piece(None, 0.0, 0.5, ("Storm",)),
    "Shootable_Hook": Piece(None, 0.0, 0.6, ("Frost", "Storm", "Powder")),
}
PIECES.update(SHOTS)
SWORDS = {u: p.length for u, p in PIECES.items() if u.startswith("Weapon_Sword_")}

# The arsenal's item (coop_rogue_arsenal.h Item) -> the users of its held piece (a named sword: only its own).
ITEM_USERS = {
    "sword": tuple(SWORDS),
    "kokiri_sword": ("Weapon_Sword_Kokiri",),
    "master_sword": ("Weapon_Sword_Master",),
    "great_sword": ("Weapon_Sword_Biggoron", "Weapon_Sword_Giant"),
    "hammer": ("Item_Hammer",),
    "stick": ("Item_DekuStick",),
    "shield": ("Weapon_Shield_Deku", "Weapon_Shield_Hylian", "Weapon_Shield_Mirror"),
    "boomerang": ("Item_Boomerang",),
    "hookshot": ("Weapon_Range_Hookshot", "Shootable_Hook"),   # (phase 5: and its flying tip)
    "slingshot": ("Weapon_Range_SlingShot", "Shootable_DekuSeed"),
    # phase 5: no held piece, the thing itself
    "bow": ("NormalArrow",),
    "bombs": ("Item_Bomb", "Item_Bombchu"),
    "nuts": ("ExpandLightField",),
}
# Phase 5: an effect row (item "effect") dresses what its parent (.of) row makes (the Effect Runner's made actors).
MADE_USERS = {"bomb_bloom": ("Item_Bomb",), "chu_pack": ("Item_Bombchu",)}
NO_MADE = {
    "dins_ember": "none: its dome is the caster's cast field (ExpandFireField, row 343), no thing of ours",
    "megaton_tremor": "none: its tremor (PlayerShockWave) has no effect keys (addendum G6)",
}
# A look the piece's user already ships (no pack key): (item, kind) -> its key.
OWN_KEYS = {("stick", "Flame"): "Chemical_Fire"}
# The items with no held piece wearing a look here, and why (coop_weapon_look.h NoPiece says the same).
NO_PIECE = {
    "dins_fire": "none: a spell has no held piece (owner question 2)",
    "nayrus_love": "none: a spell has no held piece (owner question 2)",
}

# Kind -> a theme (THEMES), or [(static set, share of the length where it sits, scale)]: at most 3 leaves a look (design
# 3, budget). The element sits along the blade, Edge at the guard / grip end, Powder at the tip (addendum A2). Edge = the sword's own
# charge glow kept small (a real spin charge still reads); Powder = the bomb's own fuse sparks + thin smoke.
LOOKS = {
    "Frost": "ice",
    "Flame": "fire",
    "Storm": "storm",
    "Edge": [("Ply_ChargeLv2_Loop_00", 0.15, 0.5), ("Ply_ChargeLv2_Loop_01", 0.15, 0.5)],
    "Powder": [("Wpn_Bomb_Lit_Start_01", 0.95, 1.0), ("Wpn_Bomb_Lit_Start_02", 0.95, 1.0)],
}


def leaves(piece, kind):
    """The leaf asset params of one key: {param define name: value}. piece: a Piece, or a blade length (m) for a
    sword-like piece on Skl_Root."""
    if not isinstance(piece, Piece):
        piece = Piece(BONE, piece, 1.0, ALL)
    look = piece.looks.get(kind, LOOKS[kind])
    places = {}
    if isinstance(look, str):
        at = [GRIP + (piece.tip - GRIP) * share for share in BLADE_SHARES] if piece.tip else [0.0]
        look = [(eset, i, scale, params) for i in range(len(at)) for eset, scale, params in THEMES[look]]
        places = dict(enumerate(at))
    out = []
    for eset, share, scale, *more in look:
        leaf = {"RuntimeAssetName": eset}
        if piece.bone:
            leaf["Bone"] = piece.bone
        leaf["Scale"] = round(scale * piece.scale, 4)
        leaf["PositionZ"] = round(places[share] if places else piece.length * share, 4)
        leaf["BitFlag"] = elink.Raw(BITFLAG)
        leaf["ModelAlphaLink"] = 1
        for params in more:
            leaf.update({k: v for k, v in params.items() if k != "Matrix" or piece.bone})   # (6 is a bone's matrix)
        out.append(leaf)
    return out


def table():
    """{weapon user: {key: [leaf params]}}."""
    return {u: {KEY % k: leaves(p, k) for k in p.kinds} for u, p in PIECES.items()}


# Trial upgrade aura (design-trial-upgrade-aura-0144 P4; fix-trial-effects-show-0152): a key per kind on Link's own
# effect users, so each kind shows on any Link, any state. The game's own leaves the aura first used are bound to Link's
# state (ELink2 Player_Adult): the shoulder water's EmissionRate is a curve of the shoulder wet rate (dry: 0 emitted),
# the burn leaves pause outside the burn (EffectPauseGroup CalcEnable, Delay type 3), the forearm fire is '@Blank', the
# heel steam rides the scorching-heat run row. Each leaf here copies the game key named in its comment with fixed values
# in place of those bindings (no property, no pause group, no curve), on the same bone; scales tuned on the owner's look.
AURA_KEY = "Coop_Aura_%s"
AURA_USERS = ("Player", "Player_Adult")
PI2 = 1.5707964
PI = 3.1415927
# Kind -> [(static set, bone, {age user: scale}, params)]: params are fixed leaf params (a tuple value: (child, adult)).
AURAS = {
    # Ply_Fire_Burn_S_00 as Chemical_Fire's arm leaves (左上腕), small, at the wrists: power in the hands.
    "Power": [("Ply_Fire_Burn_S_00", "Wrist_R", {"Player": 0.35, "Player_Adult": 0.45}, {"Matrix": 6, "ModelAlphaLink": 1}),
              ("Ply_Fire_Burn_S_00", "Wrist_L", {"Player": 0.35, "Player_Adult": 0.45}, {"Matrix": 6, "ModelAlphaLink": 1})],
    # Wet_Shoulder's 水ポタ_肩_左 / _右 with EmissionRate 1.0 in place of the wet-rate curve 166.
    "Tide": [("Ply_Wet_Shoulder", "Arm_1_L", {"Player": 0.8, "Player_Adult": 1.0},
              {"PositionX": 0.15, "RotationZ": PI2, "EmissionRate": 1.0, "FadeWhenDemo": 1}),
             ("Ply_Wet_Shoulder", "Arm_1_R", {"Player": 0.8, "Player_Adult": 1.0},
              {"PositionX": -0.15, "RotationZ": PI2, "EmissionRate": 1.0, "FadeWhenDemo": 1})],
    # ScorchingDamage's run row (蒸気_右足 / _左足_立ち止まり), outside its state.
    "Stride": [("Ply_Damage_ScorchingHeat_FootRun_01", "Toe_R", {"Player": 0.6, "Player_Adult": 0.75},
                {"Matrix": 2, "PositionX": 0.1, "RotationX": PI, "RotationY": PI, "FadeWhenDemo": 1}),
               ("Ply_Damage_ScorchingHeat_FootRun_01", "Toe_L", {"Player": 0.6, "Player_Adult": 0.75},
                {"Matrix": 2, "PositionX": -0.1, "FadeWhenDemo": 1})],
    # Chemical_Fire's 腰 with no pause group and no delay, small: a lit fuse at the belt.
    "Arsenal": [("Ply_Fire_Burn_M_00", "Spine_2", {"Player": 0.35, "Player_Adult": 0.45},
                 {"Matrix": 6, "PositionX": -0.2, "PositionY": 0.075, "PositionZ": 0.07, "ModelAlphaLink": 1})],
    # NayruLove (Skl_Root, Matrix 4) with its dissolve curves 179-181 at their full values.
    "Guard": [("Chm_Magic_Item_NayruLove_00", "Skl_Root", {"Player": 0.85, "Player_Adult": 1.0},
               {"Matrix": 4, "ShaderParam0": 1.0, "ShaderParam1": 0.3, "ShaderParam2": 1.0})],
    # Healing_HP / _MP (a one-shot glow: coop_rogue_aura.h pulses it), smaller; magic a little higher.
    "Life": [("Ply_Heal_HP_01", "Spine_1", {"Player": 0.6, "Player_Adult": 0.8},
              {"PositionX": (0.1, 0.15), "RotationY": -PI2, "RotationZ": -PI2, "ShaderParam0": 1.0, "ModelAlphaLink": 1})],
    "Magic": [("Ply_Heal_MP_01", "Spine_2", {"Player": 0.6, "Player_Adult": 0.8},
               {"PositionX": (0.1, 0.15), "RotationY": -PI2, "RotationZ": -PI2, "ShaderParam0": 1.0, "ModelAlphaLink": 1})],
}


def aura_table():
    """{Link user: {key: [leaf params]}}: 1-2 leaves a key, every value fixed."""
    out = {}
    for user in AURA_USERS:
        keys = {}
        for kind, lv in AURAS.items():
            leaves_ = []
            for eset, bone, by_user, params in lv:
                leaf = {"RuntimeAssetName": eset, "Bone": bone, "Scale": by_user[user], "BitFlag": elink.Raw(BITFLAG)}
                for k, v in params.items():
                    leaf[k] = v[AURA_USERS.index(user)] if isinstance(v, tuple) else v
                leaves_.append(leaf)
            keys[AURA_KEY % kind] = leaves_
        out[user] = keys
    return out


def sets(weapons=True):
    return sorted({lf["RuntimeAssetName"] for keys in (table() if weapons else {}).values()
                   for lv in keys.values() for lf in lv} |
                  {lf[0] for lv in AURAS.values() for lf in lv})


def kind_of(element, block):
    """The look kind of an arsenal item row (addendum G1): its element, else Edge for a scale row, Powder for a make
    row; None for anything else."""
    if element and element != "none":
        return element.capitalize()
    return {"scale": "Edge", "make": "Powder"}.get(block)


def apply(e, static_sets=None, log=print, weapons=True):
    """Adds every key of table() to the ELink e (an elink.ELink). static_sets: the always-loaded files' set names; a
    set not in it is a hard error (it would play nothing, or another file's set). A user the game lacks is skipped
    with a line. weapons False: Link's auras only (a dump without the element files). Returns [(user, key)] added."""
    if static_sets is not None:
        missing = [s for s in sets(weapons) if s not in static_sets]
        if missing:
            raise elink.ELinkError("weapon looks: not in the static effect file: " + ", ".join(missing))
    added = []
    for user, keys in (list(table().items()) if weapons else []) + list(aura_table().items()):
        try:
            e.user(user)
        except KeyError:
            log(f"weapon looks: no ELink user {user} in this game: it shows no look from the pack")
            continue
        for key, lv in keys.items():
            e.add_blend_key(user, key, lv)
            added.append((user, key))
    return added
