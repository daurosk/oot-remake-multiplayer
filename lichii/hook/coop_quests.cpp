// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_quests.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <utility>

#include "coop_shop_sale.h"

#ifdef LICHII_COOP
#include "common/logging.h"
#endif

namespace CoopQuests {
namespace {

// Read from the romfs: RSDB/Challenge.Product.111.rstbl.byml (each quest's
// steps in order) and GameData/GameDataList.Product.110.byml (the Enum whose
// RawValues are NotReady, those steps, Complete; ResetTypeValue 8, saved).
// Every value's hash is flag_hash of its name (checked in the tests).
// Meet_DekuTree's step list is also that of two minigames; 0x3372689b is the
// quest's (its BoolExp Meet_DekuTree_IsAfter_Step02_Exp, the Kokiri Shop).
//
// Shared: the quests the Threads of Time tab lists (no IsListAdventureLog
// false) whose steps only go forward. Left out, each game's own:
//   - minigames and every quest the tab does not list (their steps go back
//     and forth: Ready, Playing, Retry, Finish);
//   - SubEvent_GetSwordBigGoron (the trading sequence and the egg's timer),
//     SubEvent_MaskSalesman (the mask rentals): steps of one player's own
//     items (the trade's step follows the shared trade item held instead:
//     coop_hook.cpp FollowTradeItem, row 117);
//   - DoorOfTime (time travel stays each game's own, docs/flags.md), AllSage
//     (the Chamber of Sages; its Step01_00_01 to _03 are not in an order),
//     Defeat_Ganon and EscapeFromCrumblingGanonCastle (the final battle).
//
// SageOfShadow, SageOfSpirit and SageOfWater are shared since
// fix-quests-sage-sync (reports/fix-quests-sage-sync.md), checked against every
// event flow and room logic that sets or reads them:
//   - the game orders their steps by RawValue (the RSDB order): every
//     <quest>_IsAfter_<step>_Exp is "the Enum's place is after the step's"
//     (SubEvent_FindRichard_IsAfter_NotReady_Exp exists, so strictly after),
//     so the max rule is the game's own order;
//   - Shadow's branch: the Nocturne scene sets GotGlassTruth with the Lens in
//     the pouch, else GoToDungeon, which the Lens's room (Bottom of the Well
//     Room 06) moves to GetGlassTruth; the temple's arrival sets MeetBoss from
//     either with the Lens (a shared item). GotGlassTruth and GetGlassTruth
//     both mean "the Lens got, go to the temple": neither is skipped work;
//   - Spirit's only exact-step checks are the arrivals (Step02 -> Step03 in the
//     Wasteland, Step07 or Step07_pre00 -> Step07_00 at the temple for an
//     adult): a game raised past them is past what they set. Every other
//     setter only moves forward (gated "not after") or plays once;
//   - Water's temple door sets Step06 at every entry (CoopStory::StepFloors
//     mends it); the host keeps the higher step and writes it back;
//   - the steps while a fight runs (RSDB IsMiniGame / IsBossBattle: Dark
//     Link's Step07_00, Morpha's Step07_1_Safety and Step07_2, the Iron
//     Knuckle's Step08, Twinrova's Step09 and Step09_01, Bongo Bongo's ship,
//     BeforeBossRoom and DefeatBoss; some carry a safety setting,
//     SageOfWater_MiddleBoss) are each game's own (Quest::own): read as the
//     step below, never written to a game elsewhere, and a game in one is not
//     written to until it leaves. The step a boss's death sets (Water Step08,
//     Shadow GoToWarpPoint, Spirit Step10: CoopBossBeaten's "step after the
//     boss") is shared, as Get_StoneOfForest's and SageOfFire's are: a host
//     save past the kill must never read as before it (CoopBossBeaten's
//     HostReset would put the boss back in every guest). The mid-boss
//     deaths' steps (Step07_1, Step08_01) also come from CoopQuest's
//     death-record rules (coop_quest.cpp, "Mid-bosses").
//
// Get_StoneOfFire (the Goron Ruby) is shared since issue 60: its RawValues are
// the RSDB row's steps in the story's order (KokiriForestFire before
// KokiriForestIn is the story: Darunia sends Link to Saria), set one after the
// other by its event flows. Left out, a player who was not there for Darunia
// never got Complete, and Get_StoneOfFire_IsCompleted_Exp is what the Door of
// Time's DoorOfTime_CheckStoneNum reads (CoopQuest then moves DoorOfTime on).
// Floor Ready: Ready comes from the game's quest manager, never from a scene,
// so only a game still at NotReady (a new save's opening) is left alone.
//
// Get_Epona (0x92431c55, not listed in the tab) is shared by its end only
// (Quest::complete_only): its steps are one player's own (the song as a
// child, the race against Ingo, which goes back to ReadyForGambleRace when
// lost), but once one player has won Epona every game's quest is Complete,
// so every adult can call and ride their own Epona (each game has its own
// horse: docs/puppet.md, "Riding"). A game in the race itself
// (GambleRacePlaying, AfterWonGambleRace while LonLonRanch_PlayingGambleRace
// is 1) is left to finish it; row 150: at those steps with no race running it
// takes the end too.
//
// Row 1949 (0.15.1, "Cannot exit right now" after a continue): the same holds for the five older dungeon quests
// and the Storm song's. A step whose RSDB Challenge row arms the game's GameSafety NoEscape box (IsBossBattle with
// the quest's GameSafetySetting: Get_StoneOfFire BossBattle, Get_StoneOfForest DefeatBoss, Get_StoneOfWater
// Step13_01, SageOfFire DefeatBoss, SageOfForest Step08; a ReplaceGameSafetySetting with a box: Get_StoneOfWater
// Step12 = Get_StoneOfWater_MiddleBoss, SubEvent_GetStormSong BeforeBossRoom) is each game's own. Shared, the
// first player into the boss room put that step in every game's GameData (CoopQuest kept it from the live manager,
// kHeld, but not from GameData), the host's autosave kept it, and the next load gave the manager a fight with our
// Link outside its room: GameSafetyMgr asked for OutOfNoEscapeArea ("Cannot exit right now.") and warped Link into
// the boss room at every continue. SageOfForest Step06 stays shared: its setting
// (SageOfForest_Step06) has IsCheckSafetyArea false, no box, and it is no IsMiniGame step.
//
// A256 (saving refused for good): at an IsMiniGame step GameSafetyMgr refuses every save, unless the step's setting
// allows it (the after-boss steps' Common_DisableWarp does: they stay shared). The four on the way to a boss or a song
// are own too: Get_StoneOfForest GoToBossRoom (Gohma's door trap sets it), SageOfForest Step06_1_1 and Step07 and
// SubEvent_GetStormSong step04 (their rooms set them as Link comes in). Shared, another player's save took the step and that
// game could not save after the next load. Each game sets them itself from the step below. They are no fight (no_save): a
// game at one still takes a shared step past it. Saves that already hold such a step: OutOfFight and
// CoopBossBeaten::SavedFightStep (mended at our own save load, with or without a session, coop_saved_fights.h).
//
// Also writing quest Enums: CoopQuest (coop_quest.cpp, time-story, issue 173)
// raises DoorOfTime from our Goto_HyruleCastle; both only raise.
const std::vector<Quest>& Table() {
    static const std::vector<Quest> kQuests = {
        {0x1002b466u, "Get_StoneOfFire",
         {"NotReady", "Ready", "KakarikoVillageNpc", "KakarikoVillageLetter", "DeathMtTrailIn",
          "DeathMtTrailNpc", "GoronCityIn", "GoronCityDarniaroomNpcTalk01", "GoronCityDarniaroomOpen",
          "GoronCityDarniaTalk", "DarniaRoomKokiriTalk", "KokiriForestNPCTalk", "KokiriForestFire",
          "KokiriForestIn", "SariaMelodyGet", "SariaMelodyPlay", "DodongoCavernOpne", "DungeonStart",
          "BossBattle", "EscapeDungeon", "Complete"},
         1, false, {"BossBattle"}},  // floor: Ready (the manager's own, never a scene's); King Dodongo's fight own
        {0x19189e9du, "SageOfSpirit",
         {"NotReady", "Ready", "Step01", "Step02", "Step03", "Step04", "Step05", "Step05_01", "Step05_02",
          "Step05_03", "Step06", "Step07", "Step07_pre00", "Step07_00", "Step08", "Step08_01", "Step09",
          "Step09_01", "Step10", "Complete"},
         0, false, {"Step08", "Step09", "Step09_01"}},
        {0x3372689bu, "Meet_DekuTree", {"NotReady", "Ready", "Step01", "Step02", "Step03", "Complete"}},
        {0x44063c4eu, "SubEvent_GetMelodySun", {"NotReady", "Ready", "GetMelodySun", "Complete"}},
        {0x560a64afu, "SageOfWater",
         {"NotReady", "Ready", "Step00", "Step01", "Step03", "Step04", "Step05", "Step06", "Step07",
          "Step07_00", "Step07_1", "Step07_1_Safety", "Step07_2", "Step08", "Complete"},
         0, false, {"Step07_00", "Step07_1_Safety", "Step07_2"}},
        {0x5bca02a6u, "Get_StoneOfWater",
         {"NotReady", "Ready", "Step01", "Step02", "Step03", "Step03_Impa", "Step04", "Step05",
          "Step05_01", "Step06", "Step07", "Step08", "Step09", "Step10", "Step11", "Step12", "Step13",
          "Step13_01", "Step14", "Complete"},
         0, false, {"Step12", "Step13_01"}},  // row 1949: Big Octo's and Barinade's fights
        {0x606c3207u, "SageOfLight", {"NotReady", "Ready", "Complete"}},
        {0x682d1169u, "Meet_GreatFairy",
         {"NotReady", "Ready", "GoToTopOfMountain", "GoToFountain", "GetFairyBreath", "GoToHyruleCastle",
          "Complete"}},
        {0x7a5b9537u, "SubEvent_GetStormSong",
         {"NotReady", "Ready", "ReadyForGetStormSong", "step02", "step03", "BeforeBossRoom", "step04",
          "step05", "Complete"},
         // row 1949: BeforeBossRoom, its own NoEscape box (SubEvent_GetStormSong_BeforeBossRoom); A256: step04
         0, false, {"BeforeBossRoom", "step04"}, {"step04"}},
        {0x7a91dbd5u, "SageOfShadow",
         {"NotReady", "Ready", "GoToDungeon", "GotGlassTruth", "GetGlassTruth", "MeetBoss", "BattleOnShip",
          "BeforeBossRoom", "DefeatBoss", "GoToWarpPoint", "Complete"},
         0, false, {"BattleOnShip", "BeforeBossRoom", "DefeatBoss"}},
        {0x7d776b61u, "Get_StoneOfForest",
         {"NotReady", "Ready", "GoInside", "MeetBoss", "GoToBossRoom", "DefeatBoss", "GoToWarpPoint",
          "Complete"},
         0, false, {"GoToBossRoom", "DefeatBoss"}, {"GoToBossRoom"}},  // A256: shut in with her; row 1949: Queen Gohma's fight
        {0x92431c55u, "Get_Epona",
         {"NotReady", "Ready", "GuideToLonLonRanch", "GuideToLonLonRanchAdult", "ReadyForGetEponaSong",
          "AfterGetEponaSong", "ReadyForGambleRace", "AfterTalkMalon", "GambleRacePlaying",
          "AfterWonGambleRace", "Complete"},
         0, true},
        {0x9472302bu, "SubEvent_GetScarecrow",
         {"NotReady", "Ready", "MeetPierre", "MeetBonooru", "IntoThePast", "PlayScarecrowSong",
          "IntoTheFuture", "Complete"}},
        {0xa9632ccau, "SageOfForest",
         {"NotReady", "Ready", "Step01", "Step02", "Step03", "Step04", "Step05", "Step06", "Step06_1_0",
          "Step06_1_1", "Step06_1_2", "Step06_2", "Step07", "Step08", "Step09", "Complete"},
         0, false, {"Step06_1_1", "Step07", "Step08"}, {"Step06_1_1", "Step07"}},  // A256: the first two; row 1949: Phantom Ganon's fight
        {0xdb89c1a9u, "Goto_HyruleCastle",
         {"NotReady", "Ready", "Step01", "Step02", "Step02_01", "Step03", "Step03_01", "Step03_02",
          "Step04", "Complete"},
         2},  // floor: Step01 (Dm_SY_BancChange_EscapeDungeon sets it as Link leaves the Deku Tree)
        {0xeea87aecu, "SageOfFire",
         {"NotReady", "Ready", "StopDaruniaJr", "TalkDaruniaJr", "MoveStatue", "EnterCrater", "MeetSheik",
          "EnterTemple", "MeetDarunia", "GetBossKey", "MeetBoss", "DefeatBoss", "GoToWarpPoint",
          "Complete"},
         0, false, {"DefeatBoss"}},  // row 1949: Volvagia's fight
    };
    return kQuests;
}

// Read from the romfs flows and OOTRR v0.9.1 (flow_locations.json, story_skip.rs patch_sun_give):
// - GatheringTokenGold: the cursed father pays the 100 tokens' item, is healed (Reward100) and sets Complete; the
//   healed father, asked while it is not Complete, plays the healing again without him. CoopShopSale::kSeedGifts'
//   two Bools of the house land after it.
// - SubEvent_FindRichard event 8: IsCompleted pays rupees, else the seed's item, then Complete.
// - SubEvent_GetFireArrow: the seed's sun scene sets Step03, pays, then Complete; the scene's asker (Lake Hylia's
//   logic) runs only before Step03.
const std::vector<Quest>& SeedTable() {
    static const std::vector<Quest> kQuests = {
        {0x110f26e4u, "SubEvent_GetFireArrow", {"NotReady", "Ready", "Step01", "Step02", "Step03", "Complete"},
         0, true},
        {kTokenQuest, "GatheringTokenGold", {"NotReady", "Ready", "CollectToken", "Finish", "Complete"}, 0, true},
        {0x93e84ee3u, "SubEvent_FindRichard", {"NotReady", "Ready", "Step01", "Complete"}, 0, true},
    };
    return kQuests;
}

const Quest* FindIn(const std::vector<Quest>& t, std::uint32_t hash) {
    const auto it = std::lower_bound(t.begin(), t.end(), hash,
                                     [](const Quest& q, std::uint32_t h) { return q.hash < h; });
    return it != t.end() && it->hash == hash ? &*it : nullptr;
}

std::size_t MergeTable(const std::vector<Quest>& t, std::optional<coop::host::SharedFlags>& shared) {
    std::vector<coop::host::FlagKey> keys;
    if (shared) {
        keys = shared->keys();
    }
    const std::size_t before = shared ? shared->size() : 0;
    for (const Quest& q : t) {
        keys.push_back(coop::host::FlagKey(q.hash, std::uint16_t{0}));
    }
    shared = coop::host::SharedFlags(std::move(keys));  // sorts, drops repeats
    return shared->size() - before;
}

bool EnvOff(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return false;
    }
    const bool off = std::string_view(value) == "0";
    std::free(value);
    return off;
#else
    const char* value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "0";
#endif
}

std::int32_t Last(const Quest& quest) {
    return static_cast<std::int32_t>(quest.steps.size()) - 1;
}

bool Plain(coop::host::FlagKey key) {
    return key.kind == coop::host::FlagKeyKind::named && key.index == 0;
}

} // namespace

std::span<const Quest> Quests() {
    return Table();
}

std::span<const Quest> SeedQuests() {
    return SeedTable();
}

bool IsSeedQuest(std::uint32_t hash) {
    return FindIn(SeedTable(), hash) != nullptr;
}

const Quest* Find(std::uint32_t hash) {
    const Quest* quest = FindIn(Table(), hash);
    return quest != nullptr ? quest : FindIn(SeedTable(), hash);
}

std::optional<std::int32_t> Rank(const Quest& quest, std::uint32_t value) {
    for (std::size_t i = 0; i < quest.steps.size(); ++i) {
        if (coop::host::flag_hash(quest.steps[i]) == value) {
            return static_cast<std::int32_t>(i);
        }
    }
    return std::nullopt;
}

bool OwnStep(const Quest& quest, std::int32_t rank) {
    if (rank < 0 || static_cast<std::size_t>(rank) >= quest.steps.size()) return false;
    const std::string_view name = quest.steps[static_cast<std::size_t>(rank)];
    return std::any_of(quest.own.begin(), quest.own.end(), [&](const char* s) { return name == s; });
}

bool HeldInFight(const Quest& quest, std::int32_t rank) {
    if (!OwnStep(quest, rank)) return false;
    const std::string_view name = quest.steps[static_cast<std::size_t>(rank)];
    return std::none_of(quest.no_save.begin(), quest.no_save.end(), [&](const char* s) { return name == s; });
}

std::int32_t Shown(const Quest& quest, std::int32_t rank) {
    while (rank > 0 && OwnStep(quest, rank)) --rank;
    return rank;
}

std::uint32_t OutOfFight(std::uint32_t quest_hash, std::uint32_t value) {
    // fix-ganondorf-navi-line-0152: Defeat_Ganon is not shared (no row above), but Ganondorf's fight has a step too.
    if (quest_hash == kDefeatGanon && value == kGanondorfFight) return kBeforeGanondorf;
    const Quest* quest = Find(quest_hash);
    if (quest == nullptr) return value;
    const auto rank = Rank(*quest, value);
    if (!rank || !OwnStep(*quest, *rank)) return value;
    return ValueAt(*quest, Shown(*quest, *rank)).value_or(value);
}

// RSDB Challenge (IsMiniGame / IsBossBattle arm a step, by its ReplaceGameSafetySetting or else the quest's own
// setting), GameSafetySetting (NoEscapeRangeAreaName), the box itself from the scene's Banc (NoEscapeRangeAreaBox).
// Not here, their setting checks no area: Dark Link's Step07_00, SageOfForest Step06 and Step06_1_1, and the steps under
// Common_DisableWarp (after a boss: GoToWarpPoint, EscapeDungeon, Step14, SageOfWater Step08 and the like).
// Defeat_Ganon's steps name no setting: its own events enter the section (EventEnterGameSafetySection, before the step).
std::span<const FightBox> FightBoxes() {
    static constexpr FightBox kBoxes[] = {
        // Fights with no CoopBoss::Room: Big Octo, the way to Dead Hand and his fight, the ship, before Bongo Bongo.
        {0x5bca02a6u, "Step12", "InsideJabuJabuBelly", -32.24f, 90.80f, -93.35f, 30.0f, 30.0f, 30.0f},
        {0x7a5b9537u, "BeforeBossRoom", "BottomOfTheWell", -0.31f, 100.95f, -96.63f, 9.70f, 21.39f, 15.86f},
        {0x7a5b9537u, "step04", "BottomOfTheWell", 0.0f, 96.17f, -103.92f, 24.57f, 11.63f, 23.01f},
        {0x7a91dbd5u, "BattleOnShip", "ShadowTemple", 19.02f, 54.83f, -59.06f, 362.99f, 117.45f, 112.92f},
        {0x7a91dbd5u, "BeforeBossRoom", "ShadowTemple", -138.51f, 24.17f, 31.59f, 28.96f, 72.60f, 23.66f},
        // The boss rooms, from the first armed step on: a boss not made yet has no arrival spot (MayMoveIn).
        // (the Deku Tree's lies a quarter turn round: its x and z sizes are swapped here)
        {0x7d776b61u, "GoToBossRoom", "InsideTheDekuTree", 22.32f, 52.76f, 68.19f, 48.14f, 17.24f, 52.74f},
        {0x7d776b61u, "DefeatBoss", "InsideTheDekuTree", 22.32f, 52.76f, 68.19f, 48.14f, 17.24f, 52.74f},
        {0x1002b466u, "BossBattle", "DodongoCavern", 24.0f, 79.5f, -60.5f, 50.0f, 20.0f, 50.0f},
        {0x5bca02a6u, "Step13_01", "InsideJabuJabuBelly", 41.78f, 108.72f, -112.64f, 44.0f, 20.0f, 47.0f},
        {0xa9632ccau, "Step07", "ForestTemple", -0.17f, 78.21f, -59.37f, 37.59f, 42.06f, 43.51f},
        {0xa9632ccau, "Step08", "ForestTemple", -0.17f, 78.21f, -59.37f, 37.59f, 42.06f, 43.51f},
        // Volvagia: his room's logic sets the step as Link walks in, well before the asker that makes him.
        {0xeea87aecu, "DefeatBoss", "FireTemple", -80.25f, 106.5f, 0.0f, 85.0f, 30.0f, 85.0f},
        // Morpha: Step07_1_Safety is the step before her intro (NEXT2-306).
        {0x560a64afu, "Step07_1_Safety", "WaterTemple", -4.5f, 133.23f, -91.23f, 56.99f, 39.16f, 55.12f},
        {0x560a64afu, "Step07_2", "WaterTemple", -4.5f, 133.23f, -91.23f, 56.99f, 39.16f, 55.12f},
        {0x7a91dbd5u, "DefeatBoss", "ShadowTemple", -139.01f, -40.79f, 28.42f, 196.86f, 111.29f, 187.89f},
        // The Iron Knuckle (Step08) and the way on to Twinrova: one box with her fight.
        {0x19189e9du, "Step08", "SpiritTemple", 1.05f, 160.72f, -135.59f, 86.04f, 55.70f, 124.47f},
        {0x19189e9du, "Step09", "SpiritTemple", 1.05f, 160.72f, -135.59f, 86.04f, 55.70f, 124.47f},
        {0x19189e9du, "Step09_01", "SpiritTemple", 1.05f, 160.72f, -135.59f, 86.04f, 55.70f, 124.47f},
        // Ganondorf, and Ganon's two halves (Defeat_Ganon_InBattle, a quarter turn round: x and z sizes swapped here).
        {kDefeatGanon, "Step05", "InsideGanonCastle", -0.64f, 177.24f, -22.76f, 45.0f, 44.78f, 47.05f},
        {kDefeatGanon, "Step08", "FinalBattleField", -5.67f, 104.04f, 0.50f, 65.34f, 100.0f, 85.53f},
        {kDefeatGanon, "Step09", "FinalBattleField", -5.67f, 104.04f, 0.50f, 65.34f, 100.0f, 85.53f},
    };
    return kBoxes;
}

namespace {

// The quest manager's step of a box's quest. Defeat_Ganon is each game's own: no row in Quests().
std::optional<std::uint32_t> LiveOf(std::uint32_t quest, const StepOf& live) {
    if (!live) return std::nullopt;
    if (quest == kDefeatGanon) return live(kDefeatGanonName);
    const Quest* row = Find(quest);
    return row != nullptr ? live(coop::host::flag_hash(row->name)) : std::nullopt;
}

} // namespace

const FightBox* BoxAround(const StepOf& value, std::string_view scene, float x, float y, float z, const StepOf& live) {
    for (const FightBox& box : FightBoxes()) {
        if (box.scene != scene || !box.Inside(x, y, z)) continue;
        const std::uint32_t step = coop::host::flag_hash(box.step);
        if (value(box.quest) == step || LiveOf(box.quest, live) == step) {
            return &box;
        }
    }
    return nullptr;
}

std::string BoxReport(const StepOf& value, std::string_view scene, float x, float y, float z, const StepOf& live) {
    std::string steps;
    std::string in;
    std::vector<std::uint32_t> seen;
    for (const FightBox& box : FightBoxes()) {
        if (box.scene != scene) continue;
        if (box.Inside(x, y, z)) in += (in.empty() ? "" : ", ") + std::string(box.step);
        const Quest* quest = Find(box.quest);
        if ((quest == nullptr && box.quest != kDefeatGanon) || std::find(seen.begin(), seen.end(), box.quest) != seen.end()) continue;
        seen.push_back(box.quest);
        const auto name = [&](std::optional<std::uint32_t> v) -> std::string {
            if (!v) return "not read";
            if (quest == nullptr) {  // Defeat_Ganon: its fight steps by name
                for (const FightBox& b : FightBoxes()) {
                    if (b.quest == box.quest && coop::host::flag_hash(b.step) == *v) return b.step;
                }
                return "not in a fight";
            }
            const auto rank = Rank(*quest, *v);
            return rank ? quest->steps[static_cast<std::size_t>(*rank)] : "unknown";
        };
        steps += (steps.empty() ? "" : "; ") + std::string(quest != nullptr ? quest->name : "Defeat_Ganon") + " saved " +
                 name(value(box.quest)) + ", live " + name(LiveOf(box.quest, live));
    }
    if (steps.empty()) return steps;
    return steps + (in.empty() ? "; in no box" : "; in the box of " + in);
}

std::optional<std::uint32_t> ValueAt(const Quest& quest, std::int32_t rank) {
    if (rank < 0 || static_cast<std::size_t>(rank) >= quest.steps.size()) {
        return std::nullopt;
    }
    return coop::host::flag_hash(quest.steps[static_cast<std::size_t>(rank)]);
}

std::size_t Merge(std::optional<coop::host::SharedFlags>& shared, bool on) {
    return on ? MergeTable(Table(), shared) : 0;
}

std::size_t MergeSeedQuests(std::optional<coop::host::SharedFlags>& shared, bool on) {
    return on ? MergeTable(SeedTable(), shared) : 0;
}

std::vector<std::uint32_t> SeedQuestsNotReady(const CoopQuest::ReadEnum& value) {
    std::vector<std::uint32_t> out;
    for (const Quest& quest : SeedTable()) {
        const auto now = value(quest.hash);
        if (!now || Rank(quest, *now) == 0) out.push_back(quest.hash);
    }
    return out;
}

bool On() {
    return !EnvOff("LICHII_COOP_QUESTS");
}

std::vector<CoopQuest::StepWant> LiveWants(const CoopQuest::ReadEnum& value) {
    std::vector<CoopQuest::StepWant> wants;
    const auto add = [&](const Quest& quest) {
        const bool sent = std::any_of(CoopQuest::Quests().begin(), CoopQuest::Quests().end(),
                                      [&](const CoopQuest::Quest& q) { return q.hash == quest.hash && q.live != 0; });
        if (sent) return;
        const auto now = value(quest.hash);
        const auto rank = now ? Rank(quest, *now) : std::nullopt;
        if (!rank || *rank < std::max<std::int32_t>(quest.floor, 2)) return;
        if (quest.complete_only && *rank != Last(quest)) return;
        if (OwnStep(quest, *rank)) return;  // a fight step: the game's own, CoopQuest kHeld
        CoopQuest::StepWant w{coop::host::flag_hash(quest.name), *now, {}, quest.name};
        for (const char* step : quest.steps) w.steps.push_back(coop::host::flag_hash(step));
        wants.push_back(std::move(w));
    };
    for (const Quest& quest : Table()) add(quest);
    if (CoopShopSale::PlaysSeed()) {
        for (const Quest& quest : SeedTable()) add(quest);
    }
    return wants;
}

bool LiveOn() {
    return !EnvOff("LICHII_COOP_QUEST_LIVE");
}

void AddShared(std::optional<coop::host::SharedFlags>& shared) {
    const bool on = On();
    const std::size_t added = Merge(shared, on);
#ifdef LICHII_COOP
    LOG_INFO(Core, "coop: quests: sharing {} quests (Threads of Time, and Epona won){}", added,
             on ? "" : " (off: LICHII_COOP_QUESTS=0)");
#else
    (void)added;
#endif
}

std::optional<coop::protocol::FlagEntry> Store::read(coop::host::FlagKey key) {
    const Quest* quest = Plain(key) ? Find(key.hash) : nullptr;
    if (quest == nullptr) {
        return inner_.read(key);
    }
    const auto value = get_(quest->hash);
    if (!value) {
        return std::nullopt;
    }
    const auto rank = Rank(*quest, *value);
    if (!rank) {
        return std::nullopt;  // a value not in the list: left alone
    }
    const std::int32_t shown = quest->complete_only && *rank != Last(*quest) ? 0 : Shown(*quest, *rank);
    return coop::protocol::FlagEntry{key, coop::protocol::FlagKind::int32,
                                     static_cast<std::uint32_t>(shown)};
}

namespace {

// LonLonRanch_PlayingGambleRace (GameDataList Bool): Get_Epona's own flow sets it as a race against Ingo
// starts (Sub_Get_Epona_GambleRace_Start, Sub_Get_Epona_RambleRace_Ready) and clears it as each race ends
// (Sub_Get_Epona_RambleRace_Clean, Sub_Get_Epona_GambleRace_End).
constexpr std::uint32_t kRaceRunning = 0xa253721cu;

} // namespace

// A complete_only quest our game is finishing itself: at one of its last two steps before the end
// (GambleRacePlaying, AfterWonGambleRace for Get_Epona) while its race runs in our game. Row 150: those
// steps alone held the group's end for good: Dm_LonLon_0040 (Ingo beaten) joined in another player's
// ranch left that game at AfterWonGambleRace with no race and no horse, so Complete never came. Unread
// counts as running (held, tried again).
// A seed's quest (SeedQuests) has no race: only one its game has not readied yet waits.
bool Store::racing(const Quest& quest, std::optional<std::int32_t> now) const {
    if (IsSeedQuest(quest.hash)) return now && *now == 0;
    if (!quest.complete_only || !now || *now == Last(quest) || *now < Last(quest) - 2) return false;
    if (!get_bool_) return true;
    return get_bool_(kRaceRunning).value_or(true);
}

EponaCheck CheckEpona(const ReadHorse& read) {
    EponaCheck out{EponaHorse::full, 0};
    bool free_seen = false;
    for (std::uint32_t i = 0; i < kOwnedHorses; ++i) {
        const auto name = read(i);
        if (!name) return EponaCheck{};
        if (*name == kEponaActor) return EponaCheck{EponaHorse::owned, i};
        if (name->empty() && !free_seen) {
            free_seen = true;
            out = EponaCheck{EponaHorse::missing, i};
        }
    }
    return out;
}

bool Store::put(const Quest& quest, const coop::protocol::FlagEntry& entry, bool exact) {
    if (entry.kind != coop::protocol::FlagKind::int32) {
        ++refused_;
        return false;
    }
    std::int32_t want = static_cast<std::int32_t>(entry.value);
    const auto value = ValueAt(quest, want);
    if (!value) {
        ++refused_;
        return false;
    }
    const auto now_value = get_(quest.hash);
    const auto now = now_value ? Rank(quest, *now_value) : std::nullopt;
    if (quest.complete_only) {
        if (want != Last(quest)) {
            return true;  // only the end is shared: a save load or a lower value leaves ours
        }
        if (racing(quest, now)) {
            // In the race, or riding out after winning it: left to finish, and
            // held (busy) so it is tried again: a lost race goes back below.
            return false;
        }
        // Row 294: Complete without the horse left a game that could never win her (at Complete the
        // field Epona is gone and Ingo no longer races). The horse is registered first, the end after.
        if (quest.hash == kGetEpona && now && *now != Last(quest) && own_horse_ && !own_horse_()) {
            return false;  // not registered yet: tried again
        }
        exact = false;  // never written blind, never over a value not in the list
    }
    if (!exact && OwnStep(quest, want)) {
        ++refused_;  // a fight step is never another game's (no build of ours sends one)
        return false;
    }
    if (!exact && now && HeldInFight(quest, *now) && *now < want) {
        return false;  // in our own fight (or its blue warp): held, tried again once it moves on
    }
    if (!exact) {
        if (!now_value) {
            return false;  // unread (memory, GameData not up): not written blind
        }
        if (!now) {
            return true;  // a value not in the list: left alone, like read()
        }
        if (*now >= want) {
            return true;  // ours is as far or further: kept
        }
        if (*now < quest.floor) {
            // Before the quest's floor (Goto_HyruleCastle before Step01: still
            // in the opening): ours, left alone. Once our game reaches the
            // floor and sends it, the host's higher value comes back.
            return true;
        }
    }
    if (now && *now == want) {
        return true;
    }
    if (!set_(quest.hash, *value)) {
        return false;
    }
    raised_.push_back(Raised{quest.name, now ? quest.steps[static_cast<std::size_t>(*now)] : "?",
                             quest.steps[static_cast<std::size_t>(want)]});
    return true;
}

bool Store::write(const coop::protocol::FlagEntry& entry) {
    const Quest* quest = Plain(entry.key) ? Find(entry.key.hash) : nullptr;
    ours_ = quest != nullptr;
    return quest != nullptr ? put(*quest, entry, false) : inner_.write(entry);
}

bool Store::write_exact(const coop::protocol::FlagEntry& entry) {
    const Quest* quest = Plain(entry.key) ? Find(entry.key.hash) : nullptr;
    ours_ = quest != nullptr;
    return quest != nullptr ? put(*quest, entry, true) : inner_.write_exact(entry);
}

bool Store::write_load_back(const coop::protocol::FlagEntry& entry) {
    const Quest* quest = Plain(entry.key) ? Find(entry.key.hash) : nullptr;
    ours_ = quest != nullptr;
    return quest != nullptr ? put(*quest, entry, true) : inner_.write_load_back(entry);
}

bool Store::busy(coop::host::FlagKey key) {
    const Quest* quest = Plain(key) ? Find(key.hash) : nullptr;
    if (quest != nullptr && quest->complete_only) {
        const auto value = get_(quest->hash);
        if (racing(*quest, value ? Rank(*quest, *value) : std::nullopt)) return true;
    }
    if (quest != nullptr && !quest->own.empty()) {
        const auto value = get_(quest->hash);
        const auto rank = value ? Rank(*quest, *value) : std::nullopt;
        if (rank && HeldInFight(*quest, *rank)) return true;  // in our own fight: held
    }
    return inner_.busy(key);
}

bool Store::is_max(coop::host::FlagKey key) {
    return (Plain(key) && Find(key.hash) != nullptr) || inner_.is_max(key);
}

std::vector<Raised> Store::take_raised() {
    return std::exchange(raised_, {});
}

std::optional<StepLatch::Why> StepLatch::Reset() {
    const bool was = held_;
    held_ = false;
    left_ms_.reset();
    quiet_since_.reset();
    no_link_since_.reset();
    return was ? std::optional<Why>(Why::reset) : std::nullopt;
}

std::optional<StepLatch::Why> StepLatch::Frame(const Tick& tick) {
    if (tick.title) {
        return Reset();
    }
    const std::uint64_t now = tick.now_ms;
    if (tick.dungeon) {
        left_ms_.reset();
    } else if (held_ && !left_ms_) {
        left_ms_ = now;
    }
    if (tick.dungeon || (tick.scene && *tick.scene == kSageRoom)) {
        quiet_since_.reset();
        no_link_since_.reset();
        if (!held_) {
            held_ = true;
            if (!tick.dungeon) {
                left_ms_ = now;  // first seen in SageRoom: the dungeon is behind us already
            }
            return Why::held;
        }
        return std::nullopt;
    }
    if (!held_) {
        return std::nullopt;
    }
    if (tick.link) {
        no_link_since_.reset();
    } else if (!no_link_since_) {
        no_link_since_ = now;
    }
    if (tick.link && tick.scene && !tick.in_event) {
        if (!quiet_since_) {
            quiet_since_ = now;
        }
    } else {
        quiet_since_.reset();
    }
    std::optional<Why> why;
    if (quiet_since_ && now - *quiet_since_ >= kQuietMs) {
        why = Why::settled;
    } else if (no_link_since_ && now - *no_link_since_ >= kNoLinkMs) {
        why = Why::no_link;
    } else if (left_ms_ && now - *left_ms_ >= kLeftMs) {
        why = Why::too_long;
    }
    if (why) {
        Reset();
    }
    return why;
}

const char* LatchText(StepLatch::Why why) {
    switch (why) {
    case StepLatch::Why::held:
        return "our Link is in a dungeon or the Chamber of Sages: quest steps from other players wait until we "
               "stand 3 s outside in no event (design-boss-softlocks-0144 P2)";
    case StepLatch::Why::settled:
        return "our Link stood 3 s outside a dungeon in no event: quest steps from other players land";
    case StepLatch::Why::no_link:
        return "no Link read for 90 s after a dungeon: let go, quest steps from other players land (cap)";
    case StepLatch::Why::too_long:
        return "5 min since we left the dungeon: let go, quest steps from other players land (cap)";
    case StepLatch::Why::reset:
        return "the title screen or a save load: the dungeon latch lets go";
    }
    return "";
}

std::string LostDogLine(const LostDogHere& here) {
    const auto step = [](const std::optional<std::uint32_t>& value) -> std::string {
        const Quest* quest = FindIn(SeedTable(), kLostDog);
        if (!value || quest == nullptr) return "not read";
        for (const char* name : quest->steps) {
            if (coop::host::flag_hash(name) == *value) return name;
        }
        return "another step";
    };
    const std::string time = !here.clock_s ? "the time is not read"
                             : *here.clock_s >= 18u * 3600u || *here.clock_s < 6u * 3600u ? "night"
                                                                                         : "day";
    return "Lost Dog in the Market (at night, once Zelda's Letter was shown to the Kakariko guard): letter " +
           std::string(!here.letter_shown ? "not read" : *here.letter_shown ? "shown" : "not shown") + ", quest " +
           step(here.saved) + " (live " + step(here.live) + "), " + time;
}

} // namespace CoopQuests
