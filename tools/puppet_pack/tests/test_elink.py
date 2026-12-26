"""elink.py (the ELink2 reader / writer), weapon_looks.py (design-trial-weapon-looks-0144 P1) and power_looks.py
(design-trial-powers-0152 P1a).

A fixture file built here covers the layout rules; with COOP_TEST_ROMFS set, the game's own file is read back byte for
byte and the weapon-look keys are added and read again (every other key of every user unchanged).
"""
import glob
import os
import re
import struct
import sys
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import build, elink, power_looks, size_guard, weapon_looks, zs  # noqa: E402

GAME = os.environ.get("COOP_TEST_ROMFS", "")

DEFINES = (["footType", "AlwaysDisplayDistance", "UseCameraDistanceXZ", "CalcPauseDuringEvent"],
           [("AssetName", 4), ("RuntimeAssetName", 4), ("Eset", 0), ("EffectGroup", 4), ("EffectPauseGroup", 4),
            ("LimiterGroup", 4), ("Delay", 1), ("Duration", 1), ("Clip", 3), ("ForceCalc", 0), ("Matrix", 3),
            ("RotateSource", 3), ("Bone", 4), ("Scale", 1), ("PositionX", 1), ("PositionY", 1), ("PositionZ", 1),
            ("RotationX", 1), ("RotationY", 1), ("RotationZ", 1), ("Red", 1), ("Green", 1), ("Blue", 1),
            ("Alpha", 1), ("EmissionRate", 1), ("EmissionScale", 1), ("EmissionInterval", 1),
            ("DirectionalVel", 1), ("LifeScale", 1), ("BitFlag", 0), ("valCombo", 0), ("valPower", 1),
            ("valDampDist", 1), ("valAfterFadeSpeed", 1), ("KillWhenCutChange", 2), ("FadeWhenDemo", 2),
            ("AppearWater", 2), ("NoDispWhenFullDemo", 2), ("ModelDispLinkOnOnetime", 2), ("DemoCalcStop", 2),
            ("PauseELinkEvent", 2), ("UseCalcFrustumCulling", 2), ("ShaderParam0", 1), ("ShaderParam1", 1),
            ("ShaderParam2", 1), ("ShaderParam3", 1), ("ShaderParam4", 1), ("ShaderParam5", 1), ("ShaderParam6", 1),
            ("ShaderParam7", 1), ("DelayResolveEset", 2), ("ModelAlphaLink", 2), ("ModelDispLinkOff", 2),
            ("UseEmitterSetPosDiff", 2), ("KillWhenELinkEventDisappear", 2), ("EmitterVolumeScale", 1)],
           ["Delay"])

AURA_KEYS = sorted("Coop_Aura_" + k for k in ("Power", "Tide", "Stride", "Arsenal", "Guard", "Life", "Magic"))


def _pdt():
    users, assets, trigs = DEFINES
    rows = [(n, 0) for n in users] + assets + [(n, 1) for n in trigs]
    strs = bytearray()
    ents = bytearray()
    for n, t in rows:
        ents += struct.pack("<QQQ", len(strs), t, 0)
        strs += n.encode() + b"\0"
    body = struct.pack("<5I", 0, len(users), len(assets), 0, len(trigs)) + b"\0" * 4 + ents + strs
    body += bytes(-len(body) % 4)
    return struct.pack("<I", len(body)) + body[4:]


class Names:
    def __init__(self):
        self.b = bytearray()
        self.at = {}

    def __call__(self, s):
        if s not in self.at:
            self.at[s] = len(self.b)
            self.b += s.encode() + b"\0"
        return self.at[s]


def _user(names, calls, containers, trig_counts=(0, 0, 0, 0, 0, 0), trigs=b""):
    """calls: [(name, aid, flag, parent, param, cond)]; containers: bytes; trigs: raw trigger records."""
    nc = len(calls)
    nm = [c[0].encode() for c in calls]
    sid = sorted(range(nc), key=lambda j: nm[j])
    head = 56 + 8 + 16 + 2 * nc
    calls_at = (head + 3) & ~3
    trig = calls_at + 48 * nc + len(containers)
    hdr = [0, 1, nc, sum(1 for c in calls if c[1] != 0xffff), 0, *trig_counts, 0]
    out = bytearray(struct.pack("<12IQ", *hdr, trig))
    out += struct.pack("<Q", names("Watch"))
    out += struct.pack("<4I", 0, 0x02000000, 0, 0)
    out += struct.pack("<%dH" % nc, *sid)
    out += bytes(calls_at - len(out))
    for j, (n, aid, flag, par, prm, cond) in enumerate(calls):
        out += elink.CALL.pack(names(n), aid, flag, 1, par, 0x1000 + j, zlib.crc32(n.encode()), 0, prm, cond)
    out += containers + trigs
    return bytes(out)


def fixture():
    """A small XLNK 0x24 file: a sword-like user (two roots, a blend with two leaves, an action trigger naming the
    second leaf), an empty user and a user with a switch container."""
    names = Names()
    for s in ("Ply_Frozen_Adult_13", "Wpn_ItemArrowIce_ChargeLoop_01"):
        names(s)
    direct = [0, 0x3f800000, 4, 1]
    aps = []

    def ap(asset, eset):
        off = sum(8 + 4 * len(v) for _, v in aps)
        aps.append(((1 << 0) | (1 << 1) | (1 << 29), [1 << 24 | names(asset), 1 << 24 | names(eset), 0x05000004]))
        return off
    a0, a1, a2, a3 = ap("Blur", "Wpn_Sword_Slash_00"), ap("Spear", "Wpn_Sword_StabBlur_00"), \
        ap("Water_A", "Splash_00"), ap("Water_B", "Splash_01")
    blend = struct.pack("<4i", 3, 3, 4, 0)
    atrig = struct.pack("<IIQQiHHQ", 0xabc, 0, 4 * 48, 0, 0x7fffffff, 5, 0x4c8d, 0xffffffff)
    slot = struct.pack("<Qhh4x", names("Slot"), 0, 0)
    act = struct.pack("<QII", names("Act"), 0, 1)
    sword = _user(names, [("SpearAttack", 0, 0, -1, a1, elink.NO_COND), ("Blur_Default", 1, 0, -1, a0, elink.NO_COND),
                          ("WeaponWaterEnter", 0xffff, 1, -1, 0, elink.NO_COND),
                          ("WeaponWaterEnter_A", 2, 0, 2, a2, elink.NO_COND),
                          ("WeaponWaterEnter_B", 3, 0, 2, a3, 0x10)],
                  blend, (1, 1, 1, 0, 0, 0), slot + act + atrig)
    empty = _user(names, [], b"")
    switch = struct.pack("<iiiiQiI", 0, 1, 1, 0, names("Watch"), -1, 0xe6)
    other = _user(names, [("Fire", 0xffff, 1, -1, 0, elink.NO_COND), ("Fire_00", 0, 0, 0, a0, elink.NO_COND)],
                  switch)
    users = {"Weapon_Sword_Test": sword, "Item_Hammer": empty, "Obj_Other": other}
    for u in users:
        names(u)
    order = sorted(users, key=lambda u: zlib.crc32(u.encode()))
    pdt = _pdt()
    nu = len(order)
    po = (0x60 + 4 * nu + 7) & ~7
    p = po + 8 * nu
    body = bytearray(pdt)
    for m, v in aps:
        body += struct.pack("<Q%dI" % len(v), m, *v)
    to_pos = p + len(body)
    lp_pos = p + len(body)
    body += struct.pack("<%dI" % len(direct), *direct)
    ex = p + len(body)
    upos = []
    for u in order:
        upos.append(p + len(body))
        body += users[u]
    cond = struct.pack("<8I", 0, 0, 0, 0, 1, 2, 3, 4)
    cp = p + len(body)
    body += cond
    np_ = p + len(body)
    body += names.b
    total = p + len(body)
    h = [0x4b4e4c58, total, 0x24, sum(len(v) for _, v in aps), len(aps), 0, to_pos, 0, lp_pos, 0, 0, 0,
         len(direct), 0, 0, 0, ex, 0, nu, 0, cp, 0, np_, 0]
    out = bytearray(struct.pack("<24I", *h))
    out += struct.pack("<%dI" % nu, *(zlib.crc32(u.encode()) for u in order))
    out += bytes(po - len(out))
    out += struct.pack("<%dQ" % nu, *upos)
    out += body
    return bytes(out)


class FixtureTest(unittest.TestCase):
    def test_round_trip_is_byte_identical(self):
        d = fixture()
        e = elink.ELink(d)
        e.check()
        self.assertEqual(e.write(), d)
        self.assertEqual([k[0] for k in e.keys("Weapon_Sword_Test")],
                         ["SpearAttack", "Blur_Default", "WeaponWaterEnter", "WeaponWaterEnter_A",
                          "WeaponWaterEnter_B"])
        self.assertEqual(e.decode_asset(e.keys("Weapon_Sword_Test")[1][4])["RuntimeAssetName"], "Wpn_Sword_Slash_00")

    def test_rejects_other_versions_and_cut_files(self):
        d = bytearray(fixture())
        d[8] = 0x23
        with self.assertRaises(elink.ELinkError):
            elink.ELink(bytes(d))
        with self.assertRaises(elink.ELinkError):
            elink.ELink(fixture()[:-1])

    def test_add_key_moves_children_and_rewrites_every_reference(self):
        d = fixture()
        e = elink.ELink(d)
        before = {ui: e.tree(ui) for ui in range(len(e.users))}
        e.add_blend_key("Weapon_Sword_Test", "Coop_Look_Frost",
                        [{"RuntimeAssetName": "Ply_Frozen_Adult_13", "Bone": "Skl_Root", "Scale": 0.35,
                          "PositionZ": 0.3, "BitFlag": elink.Raw(0x05000004), "ModelAlphaLink": 1},
                         {"RuntimeAssetName": "Wpn_ItemArrowIce_ChargeLoop_01", "Bone": "Skl_Root"}])
        out = e.write()
        e2 = elink.ELink(out)
        e2.check()
        self.assertEqual(e2.write(), out)
        keys = e2.keys("Weapon_Sword_Test")
        names = [k[0] for k in keys]
        # the new root after the old roots, the old child moved by one, the leaves last
        self.assertEqual(names, ["SpearAttack", "Blur_Default", "WeaponWaterEnter", "Coop_Look_Frost",
                                 "WeaponWaterEnter_A", "WeaponWaterEnter_B", "Coop_Look_Frost_00",
                                 "Coop_Look_Frost_01"])
        self.assertEqual([k[3] for k in keys], [-1, -1, -1, -1, 2, 2, 3, 3])
        self.assertEqual([k[1] for k in keys], [0, 1, 0xffff, 0xffff, 2, 3, 4, 5])
        u = e2.user("Weapon_Sword_Test")
        self.assertEqual(struct.unpack_from("<4i", u.containers[keys[3][4]]), (3, 6, 7, 0))
        self.assertEqual(struct.unpack_from("<4i", u.containers[keys[2][4]]), (3, 4, 5, 0))
        leaf = e2.decode_asset(keys[6][4])
        self.assertEqual(leaf["AssetName"], "Coop_Look_Frost_00")
        self.assertEqual(leaf["RuntimeAssetName"], "Ply_Frozen_Adult_13")
        self.assertEqual(leaf["Bone"], "Skl_Root")
        self.assertAlmostEqual(leaf["Scale"], 0.35, places=6)
        self.assertAlmostEqual(leaf["PositionZ"], 0.3, places=6)
        self.assertEqual(leaf["BitFlag"], ("type5", 4))
        self.assertEqual(keys[5][5], 0x10)   # (a moved key keeps its condition)
        # every other user and the trigger's key are as before
        for ui in range(len(e.users)):
            rows, trig = e2.tree(ui)
            old_rows, old_trig = before[ui]
            self.assertEqual(trig, old_trig)
            kept = [r for r in rows if not r[0].startswith("Coop_Look_")]
            self.assertEqual([r[:2] + r[3:] for r in kept], [r[:2] + r[3:] for r in old_rows])
        # the key order is sorted by name
        nm = [names[j] for j in u.sid]
        self.assertEqual(nm, sorted(nm, key=lambda s: s.encode()))

    def test_empty_user_gets_its_first_key(self):
        e = elink.ELink(fixture())
        e.add_blend_key("Item_Hammer", "Coop_Look_Flame", [{"RuntimeAssetName": "Ply_Frozen_Adult_13"}])
        e2 = elink.ELink(e.write())
        e2.check()
        self.assertEqual([k[0] for k in e2.keys("Item_Hammer")], ["Coop_Look_Flame", "Coop_Look_Flame_00"])

    def test_same_key_twice_is_refused(self):
        e = elink.ELink(fixture())
        e.add_blend_key("Item_Hammer", "Coop_Look_Flame", [{"RuntimeAssetName": "Ply_Frozen_Adult_13"}])
        with self.assertRaises(elink.ELinkError):
            e.add_blend_key("Item_Hammer", "Coop_Look_Flame", [{"RuntimeAssetName": "Ply_Frozen_Adult_13"}])

    def test_new_direct_values_are_appended_and_kept(self):
        e = elink.ELink(fixture())
        n = len(e.direct)
        e.add_blend_key("Item_Hammer", "Coop_Look_Storm", [{"RuntimeAssetName": "Ply_Frozen_Adult_13",
                                                            "PositionZ": 0.123, "Scale": 1.0}])
        self.assertEqual(len(e.direct), n + 1)   # (1.0 is in the table already)
        e2 = elink.ELink(e.write())
        self.assertAlmostEqual(e2.decode_asset(e2.keys("Item_Hammer")[1][4])["PositionZ"], 0.123, places=6)


ARSENAL = os.path.join(os.path.dirname(__file__), "..", "..", "..", "lichii", "hook", "coop_rogue_arsenal.h")


def arsenal_item_rows():
    """[(id, item, element, on-hit block)] of every Kind::item row of the arsenal (coop_rogue_arsenal.h kRows)."""
    with open(ARSENAL, encoding="utf-8") as f:
        text = f.read()
    out = []
    for m in re.finditer(r"Row\{(.*?)\}\s*,\s*\n", text, re.S):
        body = m.group(1)
        ends = [i for i in (text.find("Row{", m.end()), text.find("\n};", m.end())) if i >= 0]   # (the last row: its table's end)
        body += text[m.end(): min(ends) if ends else len(text)]   # (fields after an inner {...}, like .of)
        if "Kind::item" not in body:
            continue
        get = lambda p: (re.search(p, body) or [None, None])[1]  # noqa: E731
        out.append((get(r'\.id = "(\w+)"'), get(r"\.item = Item::(\w+)"), get(r"\.element = Element::(\w+)"),
                    get(r"HitBlock::(\w+)"), get(r'\.of = "(\w+)"')))
    return out


class WeaponLooksTest(unittest.TestCase):
    def test_table_every_piece_within_budget(self):
        t = weapon_looks.table()
        self.assertEqual(sorted(t), sorted(weapon_looks.PIECES))
        self.assertEqual(len(weapon_looks.SWORDS), 5)
        for user, keys in t.items():
            self.assertTrue(keys, user)
            for key, leaves in keys.items():
                self.assertIn(key, [weapon_looks.KEY % k for k in weapon_looks.KINDS])
                self.assertTrue(1 <= len(leaves) <= 3, (user, key))
                for leaf in leaves:
                    self.assertGreaterEqual(leaf["PositionZ"], 0)
                    self.assertGreater(leaf["Scale"], 0)
            if user in weapon_looks.SWORDS:
                self.assertEqual(sorted(keys), sorted(weapon_looks.KEY % k for k in weapon_looks.KINDS))
                for leaves in keys.values():
                    for leaf in leaves:
                        self.assertEqual(leaf["Bone"], "Skl_Root")
                        self.assertGreater(leaf["PositionZ"], 0)
        self.assertNotIn("Bone", t["Weapon_Range_Hookshot"]["Coop_Look_Frost"][0])   # (its own assets name none)

    def test_element_themes_on_the_blades(self):
        # (one theme an element, three places along a blade and one on the boomerang, in the kit's sizes)
        t = weapon_looks.table()
        storm = "Enm_Bari_Electric_Wear_01"
        for user in ("Weapon_Sword_Kokiri", "Weapon_Sword_Master", "Weapon_Sword_Biggoron", "Item_DekuStick"):
            tip = weapon_looks.PIECES[user].tip
            for key, leaves in t[user].items():
                if key == "Coop_Look_Powder" or (key == "Coop_Look_Edge" and "Edge" not in weapon_looks.PIECES[user].looks):
                    continue
                self.assertEqual(len(leaves), 3, (user, key))
                self.assertEqual(len({lf["RuntimeAssetName"] for lf in leaves}), 1)
                self.assertTrue(all(lf["Matrix"] == 6 for lf in leaves))
                z = [lf["PositionZ"] for lf in leaves]
                self.assertEqual(z, sorted(z))
                self.assertTrue(0.16 < z[0] and z[2] < tip)
        self.assertEqual([lf["PositionZ"] for lf in t["Weapon_Sword_Master"]["Coop_Look_Storm"]], [0.2, 0.56, 0.92])
        self.assertEqual([(lf["RuntimeAssetName"], lf["Scale"], lf["Bone"])
                          for lf in t["Item_Boomerang"]["Coop_Look_Storm"]], [(storm, 0.32, "Bind_A")])
        edge = {u: t[u]["Coop_Look_Edge"][0]["RuntimeAssetName"] for u in (*weapon_looks.SWORDS, "Item_Boomerang")}
        self.assertEqual(edge["Weapon_Sword_Master"], "Obj_Magic_Item_Arrow_Light_Glow_00")
        self.assertEqual(edge["Weapon_Sword_Kokiri"], "Ply_Magic_FaroreWind_Marker_02")
        self.assertEqual(edge["Weapon_Sword_Biggoron"], weapon_looks.LOOKS["Edge"][0][0])   # (the shared one)
        self.assertEqual(edge["Item_Boomerang"], "Ply_Bubble_Always_00")
        for leaf in t["NormalArrow"]["Coop_Look_Frost"]:   # (a thing with no bone: no bone's matrix)
            self.assertNotIn("Matrix", leaf)

    def test_element_files_are_extracted_and_checked(self):
        from puppet_pack import dumpcheck
        for parts in (build.EFFECT_LIST_GLOB, *build.ELEMENT_EFFECT_GLOBS):
            self.assertIn("/".join(parts), dumpcheck.OPTIONAL)
        self.assertIn(build.EFFECT_LIST_GLOB, size_guard.GROWN_FILES)

    def test_theme_leaves_written_and_read_back(self):
        e = elink.ELink(fixture())
        for look in weapon_looks.THEMES:
            piece = weapon_looks.Piece("Skl_Root", 0.8, 1.0, ("Edge",), looks={"Edge": look}, tip=0.96)
            for leaf in weapon_looks.leaves(piece, "Edge"):
                got = e.decode_asset(e.add_asset_param(leaf))
                self.assertEqual((got["RuntimeAssetName"], got["Bone"], got["Matrix"]), (leaf["RuntimeAssetName"], "Skl_Root", 6))
                for k in ("Scale", "PositionZ"):
                    self.assertAlmostEqual(got[k], leaf[k], places=5)

    def test_every_item_row_has_a_piece_or_a_named_none(self):
        # (design-trial-weapon-looks-noelem-0144 A3 table test: each Kind::item row maps to one key kind by its
        # HitBlock, and to a piece user wearing that key, or to a named "none")
        rows = arsenal_item_rows()
        self.assertGreater(len(rows), 40)
        used = {}
        for rid, item, element, block, of in rows:
            kind = weapon_looks.kind_of(element, block)
            self.assertIsNotNone(kind, rid)
            if item in weapon_looks.NO_PIECE:
                continue
            if item == "effect":   # (phase 5: on what its parent row makes, or a named none)
                self.assertTrue(of, rid)
                if of in weapon_looks.NO_MADE:
                    continue
                self.assertIn(of, weapon_looks.MADE_USERS, f"{rid}: parent {of} has no made user and no named none")
                users = weapon_looks.MADE_USERS[of]
            else:
                self.assertIn(item, weapon_looks.ITEM_USERS, f"{rid}: item {item} has no piece and no named none")
                if (item, kind) in weapon_looks.OWN_KEYS:
                    continue
                users = weapon_looks.ITEM_USERS[item]
            for user in users:
                self.assertIn(kind, weapon_looks.PIECES[user].kinds, f"{rid}: {user} lacks {kind}")
                used.setdefault(user, set()).add(kind)
        # (and no key a row never asks for: the module's PackKeys is the same rows' set, weapon_look_test)
        for user, piece in weapon_looks.PIECES.items():
            self.assertEqual(set(piece.kinds), used.get(user, set()), user)
        self.assertFalse(set(weapon_looks.NO_PIECE) & set(weapon_looks.ITEM_USERS))

    def test_aura_keys_on_both_link_users_fixed_leaves(self):
        # (P4 + fix-trial-effects-show-0152: the names coop_rogue_aura.h starts, one key per kind but frost; no leaf
        # bound to Link's state: no curve / property value, no pause group, no delay, never the '@Blank' set)
        t = weapon_looks.aura_table()
        self.assertEqual(sorted(t), ["Player", "Player_Adult"])
        for user, keys in t.items():
            self.assertEqual(sorted(keys), AURA_KEYS)
            for key, leaves in keys.items():
                self.assertIn(len(leaves), (1, 2))
                for leaf in leaves:
                    self.assertIn(leaf["RuntimeAssetName"], weapon_looks.sets())
                    self.assertNotEqual(leaf["RuntimeAssetName"], "@Blank")
                    self.assertTrue(0 < leaf["Scale"] <= 1, (user, key))
                    self.assertFalse({"EffectPauseGroup", "Delay"} & set(leaf), (user, key))
                    for k, v in leaf.items():
                        self.assertIsInstance(v, (str, int, float, elink.Raw), (user, key, k))
            # (the shoulder water emits with no wet rate; the ward with its dissolve at full)
            self.assertTrue(all(lf["EmissionRate"] == 1.0 for lf in keys["Coop_Aura_Tide"]))
            self.assertEqual(keys["Coop_Aura_Guard"][0]["ShaderParam0"], 1.0)
        self.assertEqual(t["Player"]["Coop_Aura_Life"][0]["PositionX"], 0.1)
        self.assertEqual(t["Player_Adult"]["Coop_Aura_Life"][0]["PositionX"], 0.15)

    def test_aura_leaves_written_and_read_back(self):
        # (pack writer round trip: every fixed value decodes as written)
        e = elink.ELink(fixture())
        leaves = [lf for keys in weapon_looks.aura_table().values() for lv in keys.values() for lf in lv]
        for leaf in leaves:
            got = e.decode_asset(e.add_asset_param(leaf))
            for k, v in leaf.items():
                if isinstance(v, float):
                    self.assertAlmostEqual(got[k], v, places=5)
                elif isinstance(v, (str, int)):
                    self.assertEqual(got[k], v, (leaf["RuntimeAssetName"], k))

    def test_unknown_set_is_refused(self):
        e = elink.ELink(fixture())
        with self.assertRaises(elink.ELinkError):
            weapon_looks.apply(e, static_sets={"Ply_Frozen_Adult_13"}, log=lambda *_: None)

    def test_without_the_element_files_only_the_auras_are_added(self):
        e, said = elink.ELink(fixture()), []
        own = {lf[0] for lv in weapon_looks.AURAS.values() for lf in lv}   # (all a dump without them can show)
        self.assertEqual(weapon_looks.apply(e, static_sets=own, log=said.append, weapons=False), [])
        self.assertEqual(len(said), len(weapon_looks.AURA_USERS))   # (the fixture has no Link user)
        self.assertEqual(set(weapon_looks.sets(weapons=False)), own)

    def test_missing_user_is_skipped(self):
        e = elink.ELink(fixture())
        said = []
        added = weapon_looks.apply(e, static_sets=None, log=said.append)   # (the fixture's one user: Item_Hammer)
        self.assertEqual(added, [("Item_Hammer", weapon_looks.KEY % k) for k in weapon_looks.PIECES["Item_Hammer"].kinds])
        self.assertEqual(len(said), len(weapon_looks.PIECES) - 1 + len(weapon_looks.AURA_USERS))   # (+ Player, Player_Adult)


# The keys the module asks for by name: each power's, and _Big where it has two sizes (from level 4).
POWER_KEYS = sorted("Coop_Power_" + k for k in (
    "Quake", "Quake_Big", "Storm", "Storm_Big", "Frost", "Frost_Big", "FireFeet", "FireFeet_Big", "Spin", "Spin_Big",
    "Sun", "Block", "Tumble", "GuardHands"))


class PowerLooksTest(unittest.TestCase):
    def test_same_keys_on_both_ages_with_fixed_leaves(self):
        t = power_looks.table()
        self.assertEqual(sorted(t), ["Player", "Player_Adult"])
        # (nothing that ties a leaf to Link's state or holds it back)
        tied = {"EffectPauseGroup", "EffectGroup", "LimiterGroup", "Delay", "Duration", "Clip"}
        for user, keys in t.items():
            self.assertEqual(sorted(keys), POWER_KEYS)
            for key, leaves in keys.items():
                self.assertTrue(1 <= len(leaves) <= 3, key)
                self.assertLessEqual(len(key), 55)   # (LINK_EFFECT's longest name)
                for leaf in leaves:
                    self.assertNotIn("Splash", leaf["RuntimeAssetName"])
                    self.assertTrue(0 < leaf["Scale"] <= 3, (user, key))
                    self.assertFalse(tied & set(leaf), (user, key))
                    for k, v in leaf.items():
                        self.assertIsInstance(v, (str, int, float, elink.Raw), (user, key, k))

    def test_big_is_the_same_look_larger(self):
        for user, keys in power_looks.table().items():
            for key in (k for k in keys if k.endswith("_Big")):
                small, big = keys[key[:-4]], keys[key]
                self.assertEqual([lf["RuntimeAssetName"] for lf in small], [lf["RuntimeAssetName"] for lf in big])
                for a, b in zip(small, big):
                    self.assertGreater(b["Scale"], a["Scale"], (user, key))

    def test_guard_hands_is_not_the_ward(self):
        for keys in power_looks.table().values():
            leaves = keys["Coop_Power_GuardHands"]
            self.assertEqual([lf["Bone"] for lf in leaves], ["Weapon_L", "Weapon_R"])
            self.assertEqual({lf["RuntimeAssetName"] for lf in leaves}, {"Ply_Magic_NayruLove_Trigger_01"})

    def test_leaves_written_and_read_back(self):
        e = elink.ELink(fixture())
        for keys in power_looks.table().values():
            for leaf in (lf for lv in keys.values() for lf in lv):
                got = e.decode_asset(e.add_asset_param(leaf))
                for k, v in leaf.items():
                    if isinstance(v, float):
                        self.assertAlmostEqual(got[k], v, places=5)
                    elif isinstance(v, elink.Raw):
                        self.assertEqual(got[k], ("type%d" % (v.value >> 24), v.value & 0xffffff))
                    else:
                        self.assertEqual(got[k], v, (leaf["RuntimeAssetName"], k))

    def test_keys_added_round_trip_with_no_condition(self):
        e = elink.ELink(fixture())
        for key, leaves in power_looks.table()["Player"].items():
            e.add_blend_key("Weapon_Sword_Test", key, leaves)
        out = e.write()
        e2 = elink.ELink(out)
        e2.check()
        self.assertEqual(e2.write(), out)
        ours = [k for k in e2.keys("Weapon_Sword_Test") if k[0].startswith("Coop_Power_")]
        self.assertEqual(sorted(k[0] for k in ours if k[3] < 0), POWER_KEYS)
        self.assertTrue(all(k[5] == elink.NO_COND for k in ours))

    def test_unknown_set_is_refused_before_the_file_is_touched(self):
        e = elink.ELink(fixture())
        with self.assertRaises(elink.ELinkError):
            power_looks.apply(e, static_sets={"Ply_ElectricShock_00"}, log=lambda *_: None)
        self.assertEqual(e.write(), fixture())

    def test_missing_users_are_skipped(self):
        said = []
        self.assertEqual(power_looks.apply(elink.ELink(fixture()), None, said.append), [])
        self.assertEqual(len(said), 2)


@unittest.skipUnless(GAME and os.path.isdir(os.path.join(GAME, "ELink2")), "COOP_TEST_ROMFS: the game's romfs (read only)")
class GameFileTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dicts = zs.Dicts.from_romfs(GAME)
        path = sorted(glob.glob(os.path.join(GAME, *build.ELINK_GLOB)))[0]
        with open(path, "rb") as f:
            cls.data = cls.dicts.decompress(f.read())

    def test_game_file_round_trip_is_byte_identical(self):
        e = elink.ELink(self.data)
        e.check()
        self.assertEqual(e.write(), self.data)

    def table(self):
        from puppet_pack import rstb
        with open(sorted(glob.glob(os.path.join(GAME, *size_guard.TABLE_GLOB)))[0], "rb") as f:
            return rstb.Rstb.loads(self.dicts.decompress(f.read()))

    def effect_list(self, table=None, said=None, base=None):
        return build.element_effect_list(GAME, self.dicts, table or self.table(), (said if said is not None else []).append, base)

    def test_effect_list_gets_the_element_files_and_nothing_else_changes(self):
        import tempfile
        from puppet_pack import byml
        table, said = self.table(), []
        path, new, sets = self.effect_list(table, said)
        with open(path, "rb") as f:
            old = self.dicts.decompress(f.read())
        a, b = byml.loads(old), byml.loads(new)
        self.assertEqual([str(x) for x in b["StaticEsetb"]], ["static", *weapon_looks.ELEMENT_FILES])
        n = len(a["StaticTexture"])
        self.assertEqual(b["StaticTexture"][:n], a["StaticTexture"])
        more = [str(x) for x in b["StaticTexture"][n:]]
        self.assertEqual(len(more), len(set(more) - set(map(str, a["StaticTexture"]))))
        for name in more:
            self.assertTrue(os.path.isfile(os.path.join(GAME, "Tex", name + ".bntx.zs")), name)
        for k in set(a) - {"StaticEsetb", "StaticTexture"}:
            self.assertEqual(a[k], b[k])
        for leaves in weapon_looks.THEMES.values():   # (every theme's set is always loaded now)
            self.assertTrue({s for s, *_ in leaves} <= sets | build.static_effect_sets(GAME, self.dicts))
        key = "Effect/" + os.path.basename(path)[:-3]
        self.assertGreaterEqual(table.get(key), self.table().get(key) + 2 * (len(new) - len(old)))
        with tempfile.TemporaryDirectory() as d:   # (a skin's own list: added to, a file already there not twice)
            base = os.path.join(d, "list.byml.zs")
            a["StaticEsetb"] += ["Mod_Own_Glow", "Item_DinFire"]
            with open(base, "wb") as f, open(path, "rb") as g:
                f.write(build.recompress(self.dicts, g.read(), byml.dumps(a)))
            got = [str(x) for x in byml.loads(self.effect_list(base=base)[1])["StaticEsetb"]]
            self.assertEqual(got[:3], ["static", "Mod_Own_Glow", "Item_DinFire"])
            self.assertEqual(sorted(got), sorted({"static", "Mod_Own_Glow", *weapon_looks.ELEMENT_FILES}))

    def test_weapon_looks_added_and_nothing_else_changed(self):
        static = build.static_effect_sets(GAME, self.dicts) | self.effect_list()[2]
        self.assertTrue(set(weapon_looks.sets()) <= static)
        e0 = elink.ELink(self.data)
        e = elink.ELink(self.data)
        added = weapon_looks.apply(e, static, log=lambda *_: None)
        self.assertEqual(len(added), sum(len(p.kinds) for p in weapon_looks.PIECES.values())
                         + len(weapon_looks.AURAS) * len(weapon_looks.AURA_USERS))   # (weapon looks + aura keys on 2 Link users)
        out = e.write()
        self.assertLess(len(out) - len(self.data), 20 * 1024)   # (A2's 14 KB for the held pieces + phase 5's things)
        e2 = elink.ELink(out)
        e2.check()
        self.assertEqual(e2.write(), out)
        changed = {e0.hashes.index(zlib.crc32(u.encode())): u for u in (*weapon_looks.PIECES, *weapon_looks.AURA_USERS)}
        for ui in range(len(e0.users)):
            if ui not in changed:
                self.assertEqual(e2.users[ui].write(), e0.users[ui].write())
                continue
            rows, trig = e2.tree(ui)
            old_rows, old_trig = e0.tree(ui)
            self.assertEqual(trig, old_trig)
            self.assertEqual([r for r in rows if not r[0].startswith(("Coop_Look_", "Coop_Aura_"))], old_rows)
            if changed[ui] in weapon_looks.AURA_USERS:
                ours = sorted(r[0] for r in rows if r[0].startswith("Coop_Aura_") and r[1] is None)
                self.assertEqual(ours, AURA_KEYS)
            else:
                want = sorted(weapon_looks.KEY % k for k in weapon_looks.PIECES[changed[ui]].kinds)
                self.assertEqual(sorted(r[0] for r in rows if r[0] in want), want)

    def test_power_looks_added_and_nothing_else_changed(self):
        static = build.static_effect_sets(GAME, self.dicts)
        self.assertEqual([s for s in power_looks.sets() if s not in static], [])
        e0 = elink.ELink(self.data)
        e = elink.ELink(self.data)
        added = power_looks.apply(e, static, log=lambda *_: None)
        self.assertEqual(sorted(added), sorted((u, k) for u in power_looks.USERS for k in POWER_KEYS))
        out = e.write()
        self.assertLess(len(out) - len(self.data), 8 * 1024)   # (7.2 KB measured)
        e2 = elink.ELink(out)
        e2.check()
        self.assertEqual(e2.write(), out)
        changed = {e0.hashes.index(zlib.crc32(u.encode())): u for u in power_looks.USERS}
        for ui in range(len(e0.users)):
            if ui not in changed:
                self.assertEqual(e2.users[ui].write(), e0.users[ui].write())
                continue
            rows, trig = e2.tree(ui)
            old_rows, old_trig = e0.tree(ui)
            self.assertEqual(trig, old_trig)
            self.assertEqual([r for r in rows if not r[0].startswith("Coop_Power_")], old_rows)
            ours = [r for r in rows if r[0].startswith("Coop_Power_")]
            self.assertEqual(sorted(r[0] for r in ours if r[1] is None), POWER_KEYS)
            self.assertTrue(all(r[6] == elink.NO_COND for r in ours))

    def test_power_bones_are_ones_links_own_keys_use(self):
        # (each named bone is one the game's own leaves on that Link user name, so it is in the body)
        e = elink.ELink(self.data)
        for user, keys in power_looks.table().items():
            own = {e.decode_asset(c[8]).get("Bone") for c in e.user(user).calls if c[1] != elink.CONTAINER}
            for key, leaves in keys.items():
                for leaf in leaves:
                    if "Bone" in leaf:
                        self.assertIn(leaf["Bone"], own, (user, key))

    def test_player_users_take_a_key_grid_cells_follow(self):
        # (design-trial-upgrade-aura-0144 P4 adds its keys to Player / Player_Adult; Player_Adult has the file's one
        # grid container, Condition_Frozen, whose cells name its children by call index)
        e0 = elink.ELink(self.data)
        e = elink.ELink(self.data)
        leaf = {"RuntimeAssetName": weapon_looks.LOOKS["Powder"][0][0], "Bone": "Root", "Scale": 1.0}
        for user in ("Player", "Player_Adult"):
            e.add_blend_key(user, "Coop_Test_Key", [leaf, leaf])
        out = e.write()
        e2 = elink.ELink(out)
        e2.check()
        self.assertEqual(e2.write(), out)
        for user in ("Player", "Player_Adult"):
            ui = e0.hashes.index(zlib.crc32(user.encode()))
            rows, trig = e2.tree(ui)
            old_rows, old_trig = e0.tree(ui)
            self.assertEqual(trig, old_trig)
            self.assertEqual([r for r in rows if not r[0].startswith("Coop_Test_Key")], old_rows)
        grids = [r for r in e2.tree(e0.hashes.index(zlib.crc32(b"Player_Adult")))[0] if r[2][0] == "grid"]
        self.assertEqual(len(grids), 1)
        self.assertEqual(set(grids[0][2][3]), set(grids[0][2][1]))   # (every cell one of its children, both used)


    def test_build_hook_without_the_element_files_keeps_auras_and_powers(self):
        said = []
        got = build.weapon_look_elink(GAME, self.dicts, self.table(), said.append)
        keys = (len(weapon_looks.AURAS) + len(POWER_KEYS)) * len(power_looks.USERS)
        self.assertIsNotNone(got, said)
        self.assertTrue(any(f"{keys} look keys on {len(power_looks.USERS)} users" in s for s in said), said)

    def test_build_hook_writes_the_file_and_its_entry(self):
        import tempfile
        from puppet_pack import rstb
        tpath = sorted(glob.glob(os.path.join(GAME, *size_guard.TABLE_GLOB)))[0]
        with open(tpath, "rb") as f:
            table = rstb.Rstb.loads(self.dicts.decompress(f.read()))
        with open(tpath, "rb") as f:
            game_table = rstb.Rstb.loads(self.dicts.decompress(f.read()))
        key = "ELink2/" + os.path.basename(sorted(glob.glob(os.path.join(GAME, *build.ELINK_GLOB)))[0])[:-3]
        said = []
        path, new = build.weapon_look_elink(GAME, self.dicts, table, said.append, self.effect_list()[2])
        self.assertEqual(elink.ELink(new).write(), new)
        grew = len(new) - len(self.data)
        self.assertEqual(table.get(key), game_table.get(key) + 2 * grew + build.PACK_SIZE_MARGIN)
        keys = (sum(len(p.kinds) for p in weapon_looks.PIECES.values()) + len(weapon_looks.AURAS) * len(weapon_looks.AURA_USERS)
                + len(POWER_KEYS) * len(power_looks.USERS))
        self.assertLess(grew, 40 * 1024)   # (every look of ours together: 26 KB measured 2026-12-26)
        users = len(weapon_looks.PIECES) + len(weapon_looks.AURA_USERS)
        self.assertTrue(any(f"{keys} look keys on {users} users" in s for s in said), said)
        with open(path, "rb") as f:
            packed = build.recompress(self.dicts, f.read(), new)
        self.assertEqual(self.dicts.decompress(packed), new)
        with tempfile.TemporaryDirectory() as mod:
            os.makedirs(os.path.join(mod, "ELink2"))
            with open(os.path.join(mod, "ELink2", os.path.basename(path)), "wb") as f:
                f.write(packed)
            self.assertEqual(size_guard.grown_files(self.dicts, GAME, game_table, mod, table), [])
            self.assertEqual(len(size_guard.grown_files(self.dicts, GAME, game_table, mod, game_table)), 1)


@unittest.skipUnless(glob.glob(os.path.join(GAME, "Effect", "static.*")) if GAME else [], "COOP_TEST_ROMFS: the game's romfs")
class BurstTableTest(unittest.TestCase):
    def test_every_burst_set_is_in_the_always_loaded_file(self):
        """lichii/hook/coop_rogue_bursts.h: a burst asks for no file, so its set and its spare must be there in every scene."""
        from puppet_pack import byml
        root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
        with open(os.path.join(root, "lichii", "hook", "coop_rogue_bursts.h"), encoding="utf-8") as f:
            rows = re.findall(r'^    \{"(\w+)", "(\w+)", "(\w+)"', f.read(), re.M)
        self.assertGreaterEqual(len(rows), 15)
        with open(glob.glob(os.path.join(GAME, "Effect", "static.*"))[0], "rb") as f:
            sets = {str(s) for s in byml.loads(zs.Dicts.from_romfs(GAME).decompress(f.read()))["Esets"]}
        for name, own, spare in rows:
            self.assertIn(own, sets, name)
            self.assertIn(spare, sets, name)


class GridTest(unittest.TestCase):
    def test_grid_cells_found_and_wrong_size_refused(self):
        head = struct.pack("<10i", 5, 0, 1, 0, 0, 0, 0, 0, 0, 0x01020000)   # (counts 2 x 1)
        self.assertEqual(elink._grid_cells(head + struct.pack("<5i", 7, 8, 9, 0, 1)), (52, 2))
        with self.assertRaises(elink.ELinkError):
            elink._grid_cells(head)


class SizeGuardTest(unittest.TestCase):
    def test_grown_elink_needs_twice_its_growth(self):
        import tempfile
        from puppet_pack import rstb
        old, new = b"x" * 100, b"x" * 150

        class Plain:
            def decompress(self, b):
                return b
        with tempfile.TemporaryDirectory() as game, tempfile.TemporaryDirectory() as mod:
            for root, data in ((game, old), (mod, new)):
                os.makedirs(os.path.join(root, "ELink2"))
                with open(os.path.join(root, "ELink2", "elink2.Product.110.belnk.zs"), "wb") as f:
                    f.write(data)
            gt = rstb.Rstb(by_crc={rstb.Rstb.crc("ELink2/elink2.Product.110.belnk"): 400})
            short = rstb.Rstb(by_crc={rstb.Rstb.crc("ELink2/elink2.Product.110.belnk"): 450})
            ok = rstb.Rstb(by_crc={rstb.Rstb.crc("ELink2/elink2.Product.110.belnk"): 500})
            self.assertEqual(len(size_guard.grown_files(Plain(), game, gt, mod, short)), 1)
            self.assertEqual(size_guard.grown_files(Plain(), game, gt, mod, ok), [])


if __name__ == "__main__":
    unittest.main()
