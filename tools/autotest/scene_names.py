# SPDX-License-Identifier: GPL-3.0-or-later
"""The map names `warp` takes and each map's start points (`entrance`): a copy of the names in
lichii/hook/coop_start_points.inc (tests/test_playtest_bridge.py compares them), for the tools' help and errors."""
import difflib

SCENES = {
    "BarinadeStage": ("BarinadeStage",),
    "BigOctoStage": ("BigOctoStage",),
    "BongoBongoStage": ("BongoBongoStage",),
    "BottomOfTheWell": ("Well_KakarikoSide",),
    "CrumblingGanonCastle": ("BackEntrance",),
    "DarkLinkStage": ("DarkLinkStage",),
    "DeadHandStage": ("DeadHandStage",),
    "DeathMountainCrater_Adult": ("Crater_MountainTrailSide", "Crater_GoronCitySide", "OutsideOfFireTemple"),
    "DeathMountainCrater_Child": ("Crater_MountainTrailSide", "Crater_GoronCitySide", "OutsideOfFireTemple"),
    "DeathMountainTrail_Adult": ("MountainTrail_CraterSide", "MountainTrail_DodongoCavernSide",
        "MountainTrail_GoronCitySide", "MountainTrail_KakarikoSide"),
    "DeathMountainTrail_Child": ("MountainTrail_CraterSide", "MountainTrail_DodongoCavernSide",
        "MountainTrail_GoronCitySide", "MountainTrail_KakarikoSide"),
    "DesertColossus_Adult": ("DesertColossus_FromSpiritTempleRightHand", "DesertColossus_FromSpiritTempleLeftHand"),
    "DesertColossus_Child": ("DesertColossus_FromSpiritTempleRightHand", "DesertColossus_FromSpiritTempleLeftHand"),
    "DinolfosStage": ("DinolfosStage",),
    "DodongoCavern": ("DodongoCavern_MountainTrailSide",),
    "DodongoStage": ("DodongoStage",),
    "EnemyMuseum": ("EnemyMusuem",),
    "FinalBattleField": ("FinalBattleField_Entrance",),
    "FireTemple": ("FireTemple",),
    "FlareDancerStage": ("FlareDancerStage",),
    "ForestTemple": ("ForestTemple",),
    "GanonCastle": ("GanonCastleEntrance",),
    "GanonStage": ("GanonStage",),
    "GanondorfStage": ("GanondorfStage",),
    "GerudoFortress_Adult": ("GerudoFortress_FromGerudoValley", "GerudoFortress_FromHountedWasteland",
        "GerudoFortress_FromGerudoTrainingGround"),
    "GerudoThiefStage": ("GerudoThiefStage",),
    "GerudoTrainingGround": ("GerudoTrainingGround_FromGerudoFortress",),
    "GerudoValley_Adult": ("GerudoValley_FromGerudoFortress", "GerudoValley_Entrance"),
    "GerudoValley_Child": ("GerudoValley_Entrance",),
    "GohmaStage": ("GohmaStage",),
    "GoronCity_Adult": ("GoronCity_CraterSide", "GoronCity_MountainTrailSide", "GoronCity_LostWoodSide_after",
        "GoronCity_LostWoodSide_before"),
    "GoronCity_Child": ("GoronCity_CraterSide", "GoronCity_MountainTrailSide", "GoronCity_LostWoodSide_after",
        "GoronCity_LostWoodSide_before"),
    "Graveyard_Adult": ("GraveYard_KakarikoSide", "GraveYard_ShadowTempleSide", "GraveYard_KakarikoWindmillSide"),
    "Graveyard_Child": ("GraveYard_KakarikoSide", "GraveYard_ShadowTempleSide"),
    "HountedWasteland_Adult": ("HountedWasteland_FromDesertColossus",),
    "HountedWasteland_Child": ("HountedWasteland_FromDesertColossus",),
    "HyruleCastle": ("HyruleCastle_Entrance",),
    "HyruleField_Adult": ("HyruleField_FrontOfMarket", "HyruleField_FrontOfZoraRiver",
        "HyruleField_FrontOfKakarikoVillage", "HyruleField_FrontOfGerudoValley", "HyruleField_FrontOfLostWoodBridge"),
    "HyruleField_Child": ("HyruleField_FrontOfMarket", "HyruleField_FrontOfZoraRiver",
        "HyruleField_FrontOfKakarikoVillage", "HyruleField_FrontOfGerudoValley", "HyruleField_FrontOfLostWoodBridge"),
    "IceCavern": ("IceCavern_FromZoraFountain_Backdoor", "IceCavern_FromZoraFountain"),
    "InsideGanonCastle": ("Entrance",),
    "InsideJabuJabuBelly": ("InsideJabuJabuBelly_FromZoraFountain",),
    "InsideTheDekuTree": ("Entrance",),
    "IronKnuckleBlackStage": ("IronKnuckleBlackStage",),
    "IronKnuckleWhiteStage": ("IronKnuckleWhiteStage",),
    "KakarikoVillage_Adult": ("KakarikoVillage_Entrance", "Kakariko_MountainTrailSide", "Kakariko_GraveYardSide",
        "Kakariko_WellSide", "KakarikoWindmill_GraveYardSide"),
    "KakarikoVillage_Adult_Alternative": ("KakarikoVillage_Entrance", "Kakariko_MountainTrailSide",
        "Kakariko_GraveYardSide", "Kakariko_WellSide", "KakarikoWindmill_GraveYardSide"),
    "KakarikoVillage_Child": ("KakarikoVillage_Entrance", "Kakariko_MountainTrailSide", "Kakariko_GraveYardSide",
        "Kakariko_WellSide"),
    "KokiriForest_Adult": ("FrontDekuTree", "KokiriForest_FrontOfLostWood", "LostWoodBridge_FrontOfHyruleField"),
    "KokiriForest_Child": ("FrontDekuTree", "KokiriForest_FrontOfLostWood", "LostWoodBridge_FrontOfHyruleField"),
    "LizalfosStage": ("LizalfosStage",),
    "LostWood_Adult": ("LostWood_Entrance", "LostWood_FrontOfSacredForestMeadow"),
    "LostWood_Child": ("LostWood_Entrance", "LostWood_FrontOfSacredForestMeadow"),
    "Market_Adult": ("Market_Entrance_FromCastle",),
    "Market_Child": ("Market_FrontOfHyruleCastle",),
    "MegStage": ("MegStage",),
    "MorphaStage": ("MorphaStage",),
    "NaboruStage": ("NaboruStage",),
    "PhantomGanonStage": ("PhantomGanonStage",),
    "SacredForestMeadow_Adult": ("SacredForestMeadow_FrontOfLostWood",),
    "SacredForestMeadow_Child": ("SacredForestMeadow_FrontOfLostWood",),
    "ShadowTemple": ("Entrance",),
    "SpiritTemple": ("SpiritTemple_Entrance", "SpiritTemple_FromRightHand", "SpiritTemple_FromLeftHand"),
    "StalfosStage": ("StalfosStage",),
    "StalfosWeakStage": ("StalfosWeakStage",),
    "TwinrovaStage": ("TwinrovaStage",),
    "VolvagiaStage": ("VolvagiaStage",),
    "WaterTemple": ("WaterTemple_FromLakeHylia",),
    "WolfosStage": ("WolfosStage",),
    "WolfosWhiteStage": ("WolfosWhiteStage",),
    "ZoraDomain_Adult": ("ZoraDomain_FromZoraRiver", "ZoraDomain_FromZoraFountain", "ZoraDomain_FromLakeHylia"),
    "ZoraDomain_Adult_Alternative": ("ZoraDomain_FromZoraRiver", "ZoraDomain_FromZoraFountain",
        "ZoraDomain_FromLakeHylia"),
    "ZoraDomain_Child": ("ZoraDomain_FromZoraRiver", "ZoraDomain_FromZoraFountain", "ZoraDomain_FromLakeHylia"),
    "ZoraFountain_Adult": ("ZoraFountain_FromIceCavern", "ZoraFountain_FromZoraDomain"),
    "ZoraFountain_Child": ("ZoraFountain_FromZoraDomain", "ZoraFountain_FromInsideJabuJabuBelly"),
    "ZoraRiver_Adult": ("ZoraRiver_LostWoodSide", "ZoraRiver_FromZoraDomain", "ZoraRiver_Entrance"),
    "ZoraRiver_Child": ("ZoraRiver_LostWoodSide", "ZoraRiver_FromZoraDomain", "ZoraRiver_Entrance"),
}


def short_list():
    """Every map name on one line; a map with a child and an adult form is written once, as Name_(Child|Adult)."""
    out, seen = [], set()
    for name in SCENES:
        base = name.rsplit("_", 1)[0]
        if base + "_Child" in SCENES and base + "_Adult" in SCENES and name in (base + "_Child", base + "_Adult"):
            if base not in seen:
                seen.add(base)
                out.append(base + "_(Child|Adult)")
        else:
            out.append(name)
    return " ".join(out)


def warp_hint(scene):
    """What to say after a warp that failed: the start points of a map that exists, else the closest map names."""
    known = {n.lower(): n for n in SCENES}
    name = known.get(str(scene).lower())
    if name:
        return "`entrance` for %s: %s" % (name, ", ".join(SCENES[name]))
    base = [n for n in SCENES if n.lower().startswith(str(scene).lower())]
    close = base or difflib.get_close_matches(str(scene), list(SCENES), n=5, cutoff=0.5)
    return "no map is named %s%s. Maps: %s" % (scene, "; close: " + ", ".join(close) if close else "", short_list())
