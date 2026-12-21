"""Trial of Courage weapon looks (design-trial-weapon-looks-0144, phase 1): the keys the pack adds to the weapons' own
ELink users, so a weapon with an element upgrade can wear it (the module starts `Coop_Look_<Element>` on the drawn
piece's user, as the game starts the Deku Stick's own `Chemical_Fire`). Phase 4 (+ addendum noelem): every held
piece of design 4.5, and Coop_Look_Edge / Coop_Look_Powder for the rows with no element. Also the upgrade aura's
lasting keys on Link's own users (design-trial-upgrade-aura-0144 P4, AURAS below).

Every set named here is in the game's always-loaded effect file (Effect/static.*.vsetb.byml: EffectFileInfo
StaticEsetb), so no effect file, model or texture is added or loaded. A key is a blend container (every leaf plays
together); each leaf is one emitter set on the weapon model's `Skl_Root` (the bone the Master Sword's own blade glow,
`覚醒_常時_抜刀`, uses), pushed along the blade (+Z, as the Master Sword's own SpearAttack / demo sets are) by a share
of the blade's length. Lengths, shares and scales are first values, tuned on the owner's shots (design N3).
"""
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
    looks: this user's own sets for a kind, in place of LOOKS (phase 5: a bomb already shows its fuse)."""

    def __init__(self, bone, length, scale, kinds, looks=None):
        self.bone, self.length, self.scale, self.kinds = bone, length, scale, tuple(kinds)
        self.looks = dict(looks or {})


ALL = KINDS
# Weapon user -> Piece. Bones and lengths read from the game's models (Model/<project>.bfres.zs skeletons) and the
# users' own assets (ELink2): swords, stick, hammer and shields have Skl_Root (the stick's tip Effect_0 is +0.48 Z
# from it, where its own fire sits); the hammer's Skl_Root is its head (+0.555 Z from Root); the boomerang's own trail
# sits on Bind_A, the slingshot has Skl_Root (its seed point Ph_DekuSeed_1 is the game's Shoot bone); the Hookshot's
# assets name no bone. First values, tuned on the owner's shots (design N3, P4 "a model's root sits badly").
PIECES = {
    "Weapon_Sword_Kokiri": Piece(BONE, 0.45, 1.0, ALL),
    "Weapon_Sword_Master": Piece(BONE, 0.8, 1.0, ALL),
    "Weapon_Sword_Biggoron": Piece(BONE, 1.1, 1.0, ALL),
    "Weapon_Sword_Giant": Piece(BONE, 1.1, 1.0, ALL),
    "Weapon_Sword_BrokenGiant": Piece(BONE, 0.45, 1.0, ALL),
    "Item_Hammer": Piece(BONE, 0.0, 1.0, ALL),
    "Item_DekuStick": Piece(BONE, 0.48, 0.8, ("Frost", "Edge", "Powder")),   # (its flame: its own Chemical_Fire)
    "Weapon_Shield_Deku": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Weapon_Shield_Hylian": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Weapon_Shield_Mirror": Piece(BONE, 0.0, 1.0, ("Frost",)),
    "Item_Boomerang": Piece("Bind_A", 0.0, 0.6, ("Frost", "Flame", "Storm", "Edge")),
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

# Kind -> [(static set, share of the length where it sits, scale)]: at most 3 sets a look (design 3, budget). The
# element sits along the blade, Edge at the guard / grip end, Powder at the tip (addendum A2). Edge = the sword's own
# charge glow kept small (a real spin charge still reads); Powder = the bomb's own fuse sparks + thin smoke.
LOOKS = {
    "Frost": [("Ply_Frozen_Adult_13", 0.55, 0.35), ("Wpn_ItemArrowIce_ChargeLoop_01", 0.6, 1.0)],
    "Flame": [("Wpn_NormalArrow_Burn_Loop_00", 0.55, 1.0), ("Ply_Fire_Burn_S_00", 0.5, 0.5)],
    "Storm": [("Ply_ElectricShock_00", 0.55, 0.45), ("Wpn_ItemArrowLight_ChargeLoop_01", 0.6, 1.0)],
    "Edge": [("Ply_ChargeLv2_Loop_00", 0.15, 0.5), ("Ply_ChargeLv2_Loop_01", 0.15, 0.5)],
    "Powder": [("Wpn_Bomb_Lit_Start_01", 0.95, 1.0), ("Wpn_Bomb_Lit_Start_02", 0.95, 1.0)],
}


def leaves(piece, kind):
    """The leaf asset params of one key: {param define name: value}. piece: a Piece, or a blade length (m) for a
    sword-like piece on Skl_Root."""
    if not isinstance(piece, Piece):
        piece = Piece(BONE, piece, 1.0, ALL)
    out = []
    for eset, share, scale in piece.looks.get(kind, LOOKS[kind]):
        leaf = {"RuntimeAssetName": eset}
        if piece.bone:
            leaf["Bone"] = piece.bone
        leaf["Scale"] = round(scale * piece.scale, 4)
        leaf["PositionZ"] = round(piece.length * share, 4)
        leaf["BitFlag"] = elink.Raw(BITFLAG)
        leaf["ModelAlphaLink"] = 1
        out.append(leaf)
    return out


def table():
    """{weapon user: {key: [leaf params]}}."""
    return {u: {KEY % k: leaves(p, k) for k in p.kinds} for u, p in PIECES.items()}


# Trial upgrade aura (design-trial-upgrade-aura-0144 P4): three keys on Link's own effect users, so the Guard / Life /
# Magic kinds stay on instead of pulsing (the module starts `Coop_Aura_<Kind>` as it starts the game's leaf keys).
# Each is one leaf of a set the game itself keeps playing on Link while a state lasts (Nayru's Love's ward, the heart /
# magic refill glow), on the bone and offset the game's own key uses, smaller. First values, tuned on the owner's look.
AURA_KEY = "Coop_Aura_%s"
AURA_USERS = ("Player", "Player_Adult")
# Kind -> (static set, bone, {age user: (scale, PositionX)}); the game's key it copies in the comment.
AURAS = {
    "Guard": ("Chm_Magic_Item_NayruLove_00", "Spine_2", {"Player": (0.3, 0.0), "Player_Adult": (0.36, 0.0)}),  # NayruLove
    "Life": ("Ply_Heal_HP_01", "Spine_1", {"Player": (0.6, 0.1), "Player_Adult": (0.8, 0.15)}),           # Healing_HP
    "Magic": ("Ply_Heal_MP_01", "Spine_2", {"Player": (0.6, 0.1), "Player_Adult": (0.8, 0.15)}),           # Healing_MP
}


def aura_table():
    """{Link user: {key: [leaf params]}}: one leaf a key."""
    out = {}
    for user in AURA_USERS:
        keys = {}
        for kind, (eset, bone, by_user) in AURAS.items():
            scale, x = by_user[user]
            leaf = {"RuntimeAssetName": eset, "Bone": bone, "Scale": scale, "BitFlag": elink.Raw(BITFLAG)}
            if x:
                leaf["PositionX"] = x
                leaf["ModelAlphaLink"] = 1   # (as the game's Healing_HP / _MP leaves)
            keys[AURA_KEY % kind] = [leaf]
        out[user] = keys
    return out


def sets():
    own = [s for p in PIECES.values() for looks in p.looks.values() for s, _, _ in looks]
    return sorted({s for looks in LOOKS.values() for s, _, _ in looks} | set(own) | {s for s, _, _ in AURAS.values()})


def kind_of(element, block):
    """The look kind of an arsenal item row (addendum G1): its element, else Edge for a scale row, Powder for a make
    row; None for anything else."""
    if element and element != "none":
        return element.capitalize()
    return {"scale": "Edge", "make": "Powder"}.get(block)


def apply(e, static_sets=None, log=print):
    """Adds every key of table() to the ELink e (an elink.ELink). static_sets: the always-loaded file's set names; a
    set not in it is a hard error (it would play nothing, or another file's set). A user the game lacks is skipped
    with a line. Returns [(user, key)] added."""
    if static_sets is not None:
        missing = [s for s in sets() if s not in static_sets]
        if missing:
            raise elink.ELinkError("weapon looks: not in the static effect file: " + ", ".join(missing))
    added = []
    for user, keys in list(table().items()) + list(aura_table().items()):
        try:
            e.user(user)
        except KeyError:
            log(f"weapon looks: no ELink user {user} in this game: it shows no look from the pack")
            continue
        for key, lv in keys.items():
            e.add_blend_key(user, key, lv)
            added.append((user, key))
    return added
