// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <array>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_boss.h"
#include "coop_boss_beaten.h"
#include "coop_boss_scenes.h"
#include "coop_dungeon.h"
#include "coop_quests.h"
#include "coop_saved_fights.h"
#include "coop_test_paths.hpp"

namespace {

using CoopBossBeaten::Apply;
using CoopBossBeaten::BeatenSet;
using CoopBossBeaten::Write;

// A game's flags: unset ones read as nothing.
struct Flags {
    std::map<std::uint32_t, std::uint32_t> v;
    std::optional<std::uint32_t> operator()(std::uint32_t hash) const {
        const auto it = v.find(hash);
        return it == v.end() ? std::nullopt : std::optional<std::uint32_t>(it->second);
    }
};

// A game that never saw the boss die: every bool of the set at the other value, the quest at the boss step.
Flags Alive(const BeatenSet& s) {
    Flags f;
    for (const auto& b : s.bools) {
        f.v[b.hash] = b.value ? 0 : 1;
    }
    f.v[s.quest] = s.below.back();
    return f;
}

const BeatenSet& Gohma() {
    const BeatenSet* s = CoopBossBeaten::ForRoom(0);
    REQUIRE(s != nullptr);
    return *s;
}

// Our Link in the boss's area (the room and the room before its door), or not.
bool InTheArea(std::uint8_t) {
    return true;
}
bool OutOfTheArea(std::uint8_t) {
    return false;
}
const std::function<bool(std::uint8_t)> kNear = InTheArea;
const std::function<bool(std::uint8_t)> kAway = OutOfTheArea;

bool HasBool(const BeatenSet& s, std::string_view name, bool value) {
    return std::any_of(s.bools.begin(), s.bools.end(),
                       [&](const auto& b) { return b.name == name && b.value == value; });
}

} // namespace

TEST_CASE("boss beaten: the generated sets, one per boss (eight rooms, Ganondorf, Ganon), hashes from their names") {
    const auto sets = CoopBossBeaten::Sets();
    REQUIRE(sets.size() == 10);
    for (std::uint8_t room = 0; room < 10; ++room) {
        const BeatenSet* s = CoopBossBeaten::ForRoom(room);
        REQUIRE(s != nullptr);
        CAPTURE(s->boss);
        CHECK(std::string_view(s->boss) == CoopBossScenes::Bosses()[room].name);
        CHECK((CoopBoss::RoomByIndex(room) != nullptr) == (room < 8));
        REQUIRE(CoopBossBeaten::DeathScene(room).has_value());
        CHECK(s->step == coop::protocol::flag_hash(s->step_name));
        CHECK(!s->below.empty());
        CHECK(s->below.front() == coop::protocol::flag_hash("NotReady"));
        CHECK(std::find(s->below.begin(), s->below.end(), s->step) == s->below.end());
        CHECK(std::find(s->below.begin(), s->below.end(), coop::protocol::flag_hash("Complete")) == s->below.end());
        CHECK(!s->bools.empty());
        for (const auto& b : s->bools) {
            CAPTURE(b.name);
            CHECK(b.hash == coop::protocol::flag_hash(b.name));
            // the fight's own state is never given: the stale-flag mend clears it outside a boss room (issue 148).
            // Not so the floor a death leaves (boss-guest-kill-end, below).
            const auto ns = CoopDungeon::NotShared();
            CHECK((std::string_view(b.name).ends_with("_BossGroundChange") ||
                   std::find(ns.begin(), ns.end(), std::string_view(b.name)) == ns.end()));
        }
    }
    CHECK(CoopBossBeaten::ForRoom(10) == nullptr);
    CHECK_FALSE(CoopBossBeaten::DeathScene(10).has_value());
}

TEST_CASE("boss beaten: Dodongo's and Volvagia's sets hold the flag their rooms make warp and heart from (boss-guest-kill-end)") {
    // Logic/Gimmick_DodongoCavern_BossBattle_75a7 and Logic/FireTemple_Level_Room_26_Prefab_80f5: Create_WarpPrefab and
    // Obj_Heart_Container_* read this one flag. A save that has all the rest of the set still needs it.
    for (const auto& [room, name] : {std::pair<std::uint8_t, std::string>{1, "DodongoCavern_BossGroundChange"},
                                     std::pair<std::uint8_t, std::string>{4, "FireTemple_BossGroundChange"}}) {
        CAPTURE(name);
        const CoopBossBeaten::BeatenSet* set = CoopBossBeaten::ForRoom(room);
        REQUIRE(set != nullptr);
        const std::uint32_t floor = coop::protocol::flag_hash(name);
        const auto writes = CoopBossBeaten::GiveNow(room, [&](std::uint32_t hash) -> std::optional<std::uint32_t> {
            if (hash == set->quest) {
                return set->step;
            }
            for (const auto& b : set->bools) {
                if (b.hash == hash && hash != floor) {
                    return b.value ? 1u : 0u;
                }
            }
            if (hash != floor) return std::nullopt;   // (no such flag in the game: a randomizer's)
            return 0u;
        });
        REQUIRE(writes.size() == 1);
        CHECK(writes[0].hash == floor);
        CHECK(writes[0].value == 1);
    }
}

namespace {

const BeatenSet& Ganondorf() {
    const BeatenSet* s = CoopBossBeaten::ForRoom(8);
    REQUIRE(s != nullptr);
    return *s;
}

const BeatenSet& Ganon() {
    const BeatenSet* s = CoopBossBeaten::ForRoom(9);
    REQUIRE(s != nullptr);
    return *s;
}

} // namespace

TEST_CASE("boss beaten: Ganondorf and Ganon move Defeat_Ganon, each game's own quest (not shared)") {
    const BeatenSet& dorf = Ganondorf();
    const BeatenSet& ganon = Ganon();
    CHECK(std::string_view(dorf.quest_name) == "Defeat_Ganon");
    CHECK(dorf.quest == ganon.quest);
    CHECK(CoopQuests::Find(dorf.quest) == nullptr);  // coop_quests.cpp leaves the final battle out
    CHECK(std::string_view(dorf.step_name) == "Step06");
    CHECK(dorf.below.back() == coop::protocol::flag_hash("Step05"));
    CHECK(std::string_view(ganon.step_name) == "Complete");
    CHECK(ganon.below.back() == coop::protocol::flag_hash("Step09"));
    // Ganondorf's step is below Ganon's: a save past Ganondorf is still given Ganon's.
    CHECK(std::find(ganon.below.begin(), ganon.below.end(), dorf.step) != ganon.below.end());
    CHECK(HasBool(dorf, "HavePlayedEvent.Dm_InsideGanonCastle_BossOut", true));
    CHECK(HasBool(ganon, "FinalBattleField_DefeatGanonStart", true));
    CHECK(HasBool(ganon, "HavePlayedEvent.Dm_FinalBattle_BossOut", true));
}

TEST_CASE("boss beaten: GiveNow gives a boss's whole set at once and nothing twice") {
    const BeatenSet& dorf = Ganondorf();
    Flags f = Alive(dorf);
    const auto w = CoopBossBeaten::GiveNow(8, std::ref(f));
    CHECK(w.size() == dorf.bools.size() + 1);
    CHECK(std::count_if(w.begin(), w.end(), [&](const Write& x) {
              return x.is_enum && x.hash == dorf.quest && x.value == dorf.step;
          }) == 1);
    CHECK(CoopBossBeaten::GiveNow(10, std::ref(f)).empty());  // no such boss
    for (const Write& x : w) f.v[x.hash] = x.value;
    CHECK(CoopBossBeaten::GiveNow(8, std::ref(f)).empty());
    // A save already past him (Ganon beaten) is never stepped back.
    f.v[dorf.quest] = Ganon().step;
    CHECK(CoopBossBeaten::GiveNow(8, std::ref(f)).empty());
}

TEST_CASE("boss beaten: Ganondorf and Ganon are given outside the end sequence's scenes, the furthest step once") {
    const BeatenSet& dorf = Ganondorf();
    const BeatenSet& ganon = Ganon();
    const std::uint32_t step05 = coop::protocol::flag_hash("Step05");
    const auto quest_writes = [&](const std::vector<Write>& w) {
        std::vector<std::uint32_t> v;
        for (const Write& x : w) {
            if (x.is_enum) {
                CHECK(x.hash == dorf.quest);
                v.push_back(x.value);
            }
        }
        return v;
    };
    // Ganondorf alone: in his castle, the escape or Ganon's field nothing; at the next load elsewhere Step06.
    for (const char* kept : {"InsideGanonCastle", "CrumblingGanonCastle", "FinalBattleField"}) {
        CAPTURE(kept);
        CHECK(CoopBossBeaten::KeptScene(8, kept));
        CHECK(CoopBossBeaten::KeptScene(9, kept));
        Flags f = Alive(dorf);
        Apply a;
        CHECK(a.Check(std::string(kept), true, std::vector<std::uint8_t>{8}, std::ref(f), kAway).empty());
    }
    CHECK_FALSE(CoopBossBeaten::KeptScene(8, "GanonCastle"));  // the castle grounds: no fight there
    CHECK_FALSE(CoopBossBeaten::KeptScene(0, "InsideGanonCastle"));
    {
        Flags f = Alive(dorf);
        Apply a;
        const auto w = a.Check(std::string("GanonCastle"), true, std::vector<std::uint8_t>{8}, std::ref(f), kAway);
        CHECK(w.size() == dorf.bools.size() + 1);
        CHECK((quest_writes(w) == std::vector<std::uint32_t>{dorf.step}));
    }
    // Both beaten (a joiner told both, in either order): one Defeat_Ganon write, Complete.
    for (const std::vector<std::uint8_t>& beaten : {std::vector<std::uint8_t>{8, 9}, std::vector<std::uint8_t>{9, 8}}) {
        Flags f = Alive(dorf);
        for (const auto& b : ganon.bools) {
            f.v[b.hash] = b.value ? 0 : 1;
        }
        f.v[dorf.quest] = step05;
        Apply a;
        const auto w = a.Check(std::string("HyruleField"), true, beaten, std::ref(f), kAway);
        CHECK((quest_writes(w) == std::vector<std::uint32_t>{ganon.step}));
        CHECK(w.size() == dorf.bools.size() + ganon.bools.size() + 1);
    }
    // Past Ganondorf already (Step06, Step07): only Ganon's step; a finished game (Complete): no step at all.
    for (const char* at : {"Step06", "Step07"}) {
        Flags f;
        f.v[dorf.quest] = coop::protocol::flag_hash(at);
        Apply a;
        CHECK((quest_writes(a.Check(std::string("HyruleField"), true, std::vector<std::uint8_t>{8, 9}, std::ref(f), kAway)) ==
               std::vector<std::uint32_t>{ganon.step}));
    }
    Flags done;
    done.v[dorf.quest] = coop::protocol::flag_hash("Complete");
    Apply a;
    CHECK(quest_writes(a.Check(std::string("HyruleField"), true, std::vector<std::uint8_t>{8, 9}, std::ref(done), kAway))
              .empty());
}

TEST_CASE("boss beaten: Gohma's set is what a save that beat her holds (hs-gohma-death's save prep)") {
    const BeatenSet& s = Gohma();
    CHECK(std::string_view(s.quest_name) == "Get_StoneOfForest");
    CHECK(std::string_view(s.step_name) == "GoToWarpPoint");
    CHECK(HasBool(s, "Gohma_DefeatBoss", true));
    CHECK(HasBool(s, "HavePlayedEvent.Dm_Deku_BossIn", true));
    CHECK(HasBool(s, "HavePlayedEvent.Dm_Deku_BossOut", true));
    CHECK(HasBool(s, "HavePlayedEvent.InsideTheDekuTree_BossDie", true));
    CHECK(!HasBool(s, "InsideTheDekuTree_BossArea_ShutIn", true));
    CHECK(HasBool(*CoopBossBeaten::ForRoom(1), "Enemy_DungeonBoss_Dodongo_BossAppear", false));
    CHECK(HasBool(*CoopBossBeaten::ForRoom(5), "Morpha_DeleteWater", true));
}

TEST_CASE("boss beaten: the shared quests' steps agree with CoopQuests (the step after the boss, the ones before)") {
    int checked = 0;
    for (const BeatenSet& s : CoopBossBeaten::Sets()) {
        const CoopQuests::Quest* q = CoopQuests::Find(s.quest);
        if (q == nullptr) {
            continue;  // Defeat_Ganon is not shared (coop_quests.cpp)
        }
        CAPTURE(s.quest_name);
        CHECK(std::string_view(q->name) == s.quest_name);
        const auto at = CoopQuests::Rank(*q, s.step);
        REQUIRE(at.has_value());
        REQUIRE(s.below.size() == static_cast<std::size_t>(*at));
        for (std::size_t i = 0; i < s.below.size(); ++i) {
            CHECK(s.below[i] == coop::protocol::flag_hash(q->steps[i]));
        }
        ++checked;
    }
    CHECK(checked == 8);  // and SageOfWater, SageOfShadow, SageOfSpirit since fix-quests-sage-sync
}

TEST_CASE("boss beaten: record") {
    CoopBossBeaten::Record r;
    CHECK(r.Add(0));
    CHECK(!r.Add(0));
    CHECK(r.Add(9));    // Ganon: no dungeon room, a set of its own
    CHECK(!r.Add(10));  // no boss
    CHECK(r.Add(3));
    CHECK((r.Rooms() == std::vector<std::uint8_t>{0, 9, 3}));
    r.Clear();
    CHECK(r.Rooms().empty());
}

TEST_CASE("boss beaten: record, a death told after the host's FLAG_RESET came in outlives that reset's clear") {
    // fix-rejoin-stale-save-0143 round 2: a rejoiner is told the load it missed, then the deaths since it.
    CoopBossBeaten::Record r;
    CHECK(r.Add(0));    // before the load: gone with it
    r.MarkReset();      // the FLAG_RESET came in (network thread)
    CHECK(r.Add(3));    // the group beat it after the load
    CHECK(!r.Add(0));   // told again after the load: kept too
    r.Clear(true);      // the frame takes the reset (as a guest)
    CHECK((r.Rooms() == std::vector<std::uint8_t>{3, 0}));
    CHECK(r.SeenMask() == 0x0009);
    r.Clear(true);      // a later reset with no mark: all gone
    CHECK(r.Rooms().empty());
    r.MarkReset();      // a mark left from our guest time, then our own load as host: all gone, the mark too
    CHECK(r.Add(5));
    r.Clear();
    CHECK(r.Rooms().empty());
    CHECK(r.Add(6));
    r.Clear(true);
    CHECK(r.Rooms().empty());
    r.MarkReset();
    r.ForgetSession();  // out of the session: the mark goes too
    CHECK(r.Add(2));
    r.Clear(true);
    CHECK(r.Rooms().empty());
}

TEST_CASE("boss beaten: given one way, once per scene load, never in the boss's area") {
    const BeatenSet& s = Gohma();
    const std::vector<std::uint8_t> beaten{0};
    Flags f = Alive(s);
    Apply a;
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);

    // In the boss's area of the Deku Tree: D9, its own death runs there; nothing given.
    CHECK(a.Check(deku, true, beaten, std::ref(f), kNear).empty());
    // Loading, then a field: nothing before Link's place reads.
    CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("KokiriForest"), false, beaten, std::ref(f), kAway).empty());
    std::vector<Write> w = a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway);
    REQUIRE(w.size() == s.bools.size() + 1);
    for (const auto& b : s.bools) {
        CHECK(std::any_of(w.begin(), w.end(), [&](const Write& x) {
            return !x.is_enum && x.hash == b.hash && x.value == (b.value ? 1u : 0u);
        }));
    }
    CHECK(w.back().is_enum);
    CHECK(w.back().hash == s.quest);
    CHECK(w.back().value == s.step);
    // Once per scene load.
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    // The writes took: the next scene load finds nothing to give.
    for (const Write& x : w) {
        f.v[x.hash] = x.value;
    }
    CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    // A reload of an older save of ours (the boss alive in it again): the next scene load gives it again (#241).
    f = Alive(s);
    CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("HyruleField"), true, beaten, std::ref(f), kAway).size() == s.bools.size() + 1);
}

TEST_CASE("boss beaten: a finished dungeon is never stepped back, unread flags are left alone") {
    const BeatenSet& s = Gohma();
    const std::vector<std::uint8_t> beaten{0};
    Flags f = Alive(s);
    f.v[s.quest] = coop::protocol::flag_hash("Complete");
    f.v.erase(s.bools.front().hash);
    Apply a;
    const std::vector<Write> w = a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway);
    CHECK(w.size() == s.bools.size() - 1);
    CHECK(std::none_of(w.begin(), w.end(), [](const Write& x) { return x.is_enum; }));
    CHECK(std::none_of(w.begin(), w.end(), [&](const Write& x) { return x.hash == s.bools.front().hash; }));
}

TEST_CASE("boss beaten: a boss beaten while we stand in a scene is given at its next load, never mid-scene") {
    // boss-away-crash (review of c78d17c4): Kokiri Forest's Npc_Kokiri_011 reads Gohma_DefeatBoss live, and in the game
    // alone it never changes while Kokiri Forest is loaded (the kill is in the Deku Tree).
    const BeatenSet& s = Gohma();
    Flags f = Alive(s);
    Apply a;
    CHECK(a.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway).empty());  // co-op idle or nothing beaten
    const std::vector<std::uint8_t> beaten{0};
    // The guests beat Gohma while we stand in Kokiri Forest: nothing written in this scene, however long we stay.
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    // The next load (the same scene again too): given then, once.
    CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).size() == s.bools.size() + 1);
    CHECK(a.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    // A scene reached without a loading frame between (a new scene name): that is a load too.
    Apply b;
    CHECK(b.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway).empty());
    CHECK(b.Check(std::string("KokiriForest"), true, beaten, std::ref(f), kAway).empty());
    CHECK(b.Check(std::string("LostWoods"), true, beaten, std::ref(f), kAway).size() == s.bools.size() + 1);
}

TEST_CASE("boss beaten: every boss's set waits for the next load when beaten mid-scene") {
    // Every set, not only Gohma's: Dodongo's BossOut is read by Death Mountain Trail, Phantom Ganon's
    // SageOfForest_IsBefore_Step08 by Kokiri Forest. A field none of the bosses is in.
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        CAPTURE(set.boss);
        Flags f = Alive(set);
        Apply a;
        const std::vector<std::uint8_t> beaten{set.room};
        CHECK(a.Check(std::string("HyruleField"), true, {}, std::ref(f), kAway).empty());
        CHECK(a.Check(std::string("HyruleField"), true, beaten, std::ref(f), kAway).empty());
        CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
        CHECK_FALSE(a.Check(std::string("HyruleField"), true, beaten, std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: a record cleared mid-scene (the host loaded a save) gives nothing in that scene") {
    const BeatenSet& s = Gohma();
    Flags f = Alive(s);
    Apply a;
    const std::vector<std::uint8_t> beaten{0};
    CHECK(a.Check(std::string("KokiriForest"), false, beaten, std::ref(f), kAway).empty());  // loaded with it, place unread
    CHECK(a.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway).empty());       // cleared before it was given
}

TEST_CASE("boss beaten: only a proven death is one (a game took the boss's death event itself)") {
    namespace proto = coop::protocol;
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    const auto scene = [](std::uint8_t boss, const std::string& where, proto::BossSceneKind kind) {
        return proto::Message{proto::BossScene{2, where, boss, kind, {}}};
    };
    CHECK(CoopBossBeaten::ProvenDeath(scene(0, deku, proto::BossSceneKind::outro_start)) == std::uint8_t{0});
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(0, "GohmaStage", proto::BossSceneKind::outro_start)));  // boss rush
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(0, deku, proto::BossSceneKind::intro_start)));
    CHECK(CoopBossBeaten::ProvenDeath(scene(0, deku, proto::BossSceneKind::outro_end)) == std::uint8_t{0});
    // Ganondorf in his castle, Ganon on his field; never their boss rush stages or another scene.
    CHECK(CoopBossBeaten::ProvenDeath(scene(8, "InsideGanonCastle", proto::BossSceneKind::outro_start)) ==
          std::uint8_t{8});
    CHECK(CoopBossBeaten::ProvenDeath(scene(9, "FinalBattleField", proto::BossSceneKind::outro_end)) == std::uint8_t{9});
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(8, "GanondorfStage", proto::BossSceneKind::outro_start)));
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(9, "GanonStage", proto::BossSceneKind::outro_start)));
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(9, "InsideGanonCastle", proto::BossSceneKind::outro_start)));
    CHECK_FALSE(CoopBossBeaten::ProvenDeath(scene(10, "InsideGanonCastle", proto::BossSceneKind::outro_start)));
    // BOSS_ROOM defeated is maybe a guess (a long event, no reading): never one, from anyone.
    for (const std::uint8_t player : {std::uint8_t{0}, std::uint8_t{2}}) {
        CHECK_FALSE(
            CoopBossBeaten::ProvenDeath(proto::Message{proto::BossRoom{player, deku, 0, proto::BossState::defeated}}));
    }
}

TEST_CASE("boss beaten: BOSS_SCENE's boss index is the room for the eight dungeon bosses") {
    const auto bosses = CoopBossScenes::Bosses();
    for (std::uint8_t i = 0; i < 8; ++i) {
        CHECK(bosses[i].room == static_cast<int>(i));
    }
}

TEST_CASE("boss beaten: in the boss's own dungeon, out of its area, given live (rows 136/137)") {
    // Every dungeon boss (child and adult): a player elsewhere in the dungeon when the others win. The room's logic
    // reads the set live (Gohma: Create_WarpPrefab <- Gohma_DefeatBoss), so it is given at once, not at another
    // scene's load: else that player's boss room has the boss deleted by the shared quest and no warp.
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room);
        if (room == nullptr) {
            continue;  // Ganondorf and Ganon: no room, their end sequence's scenes wait (next case)
        }
        CAPTURE(set.boss);
        const std::string dungeon(room->scene);
        CHECK(CoopBossBeaten::InDungeon(set.room, dungeon));
        CHECK_FALSE(CoopBossBeaten::InDungeon(set.room, "HyruleField"));
        Flags f = Alive(set);
        Apply a;
        // The scene loaded before the death: nothing yet.
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kAway).empty());
        // The death is recorded while we stand elsewhere in the dungeon: given now, mid-scene.
        const std::vector<std::uint8_t> beaten{set.room};
        const std::vector<Write> w = a.Check(dungeon, true, beaten, std::ref(f), kAway);
        CHECK(w.size() == set.bools.size() + 1);
        // Once.
        CHECK(a.Check(dungeon, true, beaten, std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: in the boss's area it waits (D9) and is given once we are out of it") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    Flags f = Alive(s);
    Apply a;
    const std::vector<std::uint8_t> beaten{0};
    bool near = true;
    const std::function<bool(std::uint8_t)> where = [&](std::uint8_t room) { return room == 0 && near; };
    CHECK(a.Check(deku, true, beaten, std::ref(f), where).empty());
    CHECK(a.Check(deku, true, beaten, std::ref(f), where).empty());
    // Our game's own death played (D9): nothing left to give when we walk out.
    Flags played = f;
    for (const auto& b : s.bools) {
        played.v[b.hash] = b.value ? 1 : 0;
    }
    played.v[s.quest] = s.step;
    near = false;
    CHECK(a.Check(deku, true, beaten, std::ref(played), where).empty());
    // Not played (we came in after it, or its event was refused): given out of the area.
    Apply b;
    near = true;
    CHECK(b.Check(deku, true, beaten, std::ref(f), where).empty());
    near = false;
    CHECK(b.Check(deku, true, beaten, std::ref(f), where).size() == s.bools.size() + 1);
}

TEST_CASE("boss beaten: another boss's dungeon or a field still waits for the next load") {
    // Gohma beaten while we stand in Dodongo's Cavern: Kokiri Forest's readers are not loaded, but the rule for
    // scenes that are not the boss's own stays (47b2bd06): the next load.
    const BeatenSet& s = Gohma();
    Flags f = Alive(s);
    Apply a;
    const std::string dodongo(CoopBoss::RoomByIndex(1)->scene);
    REQUIRE(dodongo != std::string(CoopBoss::RoomByIndex(0)->scene));
    const std::vector<std::uint8_t> beaten{0};
    CHECK(a.Check(dodongo, true, {}, std::ref(f), kAway).empty());
    CHECK(a.Check(dodongo, true, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(std::nullopt, false, beaten, std::ref(f), kAway).empty());
    CHECK(a.Check(dodongo, true, beaten, std::ref(f), kAway).size() == s.bools.size() + 1);
}

TEST_CASE("boss beaten: a record cleared in the dungeon (the host loaded a save) gives nothing live") {
    const BeatenSet& s = Gohma();
    Flags f = Alive(s);
    Apply a;
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());  // co-op idle or solo: the record is empty
    CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
}

namespace {

// A game that held the boss beaten (its own kill, D9 or the group's set) whose shared quest the host's older save
// just set back to `step`.
Flags BeatenThenReset(const BeatenSet& s, std::uint32_t step) {
    Flags f;
    for (const auto& b : s.bools) {
        f.v[b.hash] = b.value ? 1 : 0;
    }
    f.v[s.quest] = step;
    return f;
}

bool Shared(const BeatenSet& s) {
    return CoopQuests::Find(s.quest) != nullptr;
}

} // namespace

TEST_CASE("boss beaten: the host's older save, a boss alive in it: the Bools its death raised go back (row 138)") {
    int shared = 0;
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        CAPTURE(set.boss);
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room);
        if (!Shared(set) || room == nullptr) {
            continue;
        }
        ++shared;
        const std::string dungeon(room->scene);
        Flags f = BeatenThenReset(set, set.below.back());
        Apply a;
        a.HostReset(true);
        const std::vector<Write> w = a.Check(dungeon, true, {}, std::ref(f), kAway);
        for (const auto& b : set.bools) {
            const std::string_view name(b.name);
            const auto it = std::find_if(w.begin(), w.end(), [&](const Write& x) { return x.hash == b.hash; });
            CAPTURE(name);
            if (b.value && name.ends_with("_BossIn")) {
                CHECK(it == w.end());  // the intro: a save from after it has it
            } else if (b.value) {
                REQUIRE(it != w.end());
                CHECK(it->revert);
                CHECK_FALSE(it->is_enum);
                CHECK(it->value == 0);
            }
        }
        CHECK(std::none_of(w.begin(), w.end(), [](const Write& x) { return x.is_enum || !x.revert; }));
        // Once.
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kAway).empty());
    }
    CHECK(shared == 8);  // Gohma, King Dodongo, Barinade, Phantom Ganon, Volvagia, Morpha, Bongo Bongo, Twinrova
}

TEST_CASE("boss beaten: after the host's reset Gohma's warp goes, her intro stays") {
    const BeatenSet& s = Gohma();
    Flags f = BeatenThenReset(s, s.below.back());
    Apply a;
    a.HostReset(true);
    const std::vector<Write> w = a.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway);
    std::vector<std::string_view> names;
    for (const Write& x : w) {
        names.emplace_back(x.name);
    }
    std::sort(names.begin(), names.end());
    CHECK(names == std::vector<std::string_view>{"Gohma_DefeatBoss", "HavePlayedEvent.Dm_Deku_BossOut",
                                                 "HavePlayedEvent.InsideTheDekuTree_BossDie"});
}

TEST_CASE("boss beaten: a reset's put-back waits in the boss's area, then is given out of it") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    Flags f = BeatenThenReset(s, s.below.back());
    Apply a;
    a.HostReset(true);
    bool near = true;
    const std::function<bool(std::uint8_t)> where = [&](std::uint8_t room) { return room == 0 && near; };
    CHECK(a.Check(deku, true, {}, std::ref(f), where).empty());
    CHECK(a.Check(std::nullopt, false, {}, std::ref(f), where).empty());  // a load keeps it waiting
    CHECK(a.Check(deku, false, {}, std::ref(f), where).empty());          // Link's place not read yet
    CHECK(a.Check(deku, true, {}, std::ref(f), where).empty());
    near = false;
    CHECK(a.Check(deku, true, {}, std::ref(f), where).size() == 3);
}

TEST_CASE("boss beaten: SageOfForest_IsBefore_Step08 follows the quest the host's save set") {
    const BeatenSet* s = CoopBossBeaten::ForRoom(3);
    REQUIRE(s != nullptr);
    REQUIRE(HasBool(*s, "SageOfForest_IsBefore_Step08", false));
    const std::uint32_t is_before = coop::protocol::flag_hash("SageOfForest_IsBefore_Step08");
    const std::string forest(CoopBoss::RoomByIndex(3)->scene);
    {  // the host's save at Step07: before Step08, so true
        Flags f = BeatenThenReset(*s, coop::protocol::flag_hash("Step07"));
        Apply a;
        a.HostReset(true);
        const std::vector<Write> w = a.Check(forest, true, {}, std::ref(f), kAway);
        const auto it = std::find_if(w.begin(), w.end(), [&](const Write& x) { return x.hash == is_before; });
        REQUIRE(it != w.end());
        CHECK(it->value == 1);
    }
    {  // at Step08 (the fight): not before it, stays false
        Flags f = BeatenThenReset(*s, coop::protocol::flag_hash("Step08"));
        Apply a;
        a.HostReset(true);
        const std::vector<Write> w = a.Check(forest, true, {}, std::ref(f), kAway);
        CHECK(std::none_of(w.begin(), w.end(), [&](const Write& x) { return x.hash == is_before; }));
        CHECK_FALSE(w.empty());  // the death's own Bools still go back
    }
}

TEST_CASE("boss beaten: a reset leaves a boss beaten in the host's save, a boss beaten again, unshared quests") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    {  // the host's save beat her too: the quest past DefeatBoss
        Flags f = BeatenThenReset(s, s.step);
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
    }
    {  // beaten again after the reset (in the record): nothing put back; the group's set (G2) raises the quest the
       // reset set back, its Bools already beaten
        Flags f = BeatenThenReset(s, s.below.back());
        Apply a;
        a.HostReset(true);
        const std::vector<std::uint8_t> beaten{0};
        const std::vector<Write> w = a.Check(deku, true, beaten, std::ref(f), kAway);
        REQUIRE(w.size() == 1);
        CHECK(w[0].is_enum);
        CHECK(w[0].hash == s.quest);
        CHECK(w[0].value == s.step);
        CHECK_FALSE(w[0].revert);
    }
    {  // LICHII_COOP_QUESTS=0: no quest follows the host
        Flags f = BeatenThenReset(s, s.below.back());
        Apply a;
        a.HostReset(false);
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
    }
    // Each game's own quests (SageOfWater, SageOfShadow, SageOfSpirit, Defeat_Ganon): the host does not reset them.
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        if (Shared(set)) {
            continue;
        }
        CAPTURE(set.boss);
        Flags f = BeatenThenReset(set, set.below.back());
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(std::string("HyruleField"), true, {}, std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: solo, co-op idle and the host's own load write nothing") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    {  // no host reset ever (solo / co-op idle): a beaten save stays beaten
        Flags f = BeatenThenReset(s, s.below.back());
        Apply a;
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
    }
    {  // the host's own save load: its game already holds the alive values
        Flags f = Alive(s);
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
    }
    {  // Reset (out of the session) drops a waiting put-back
        Flags f = BeatenThenReset(s, s.below.back());
        Apply a;
        a.HostReset(true);
        a.Reset();
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: in the boss's area, given once no death of ours can run there (row 136)") {
    // A game that came into the area after the death (walked in during the others' cutscene, fell into the room
    // later, joined there, Game Over / a load into the room) or whose ask was refused (the death flow alone): D9
    // runs nothing more, so the room's logic gets the flags its warp and container read, as the death setting
    // writes them in that room.
    for (std::uint8_t room = 0; room < 8; ++room) {
        CAPTURE(room);
        const BeatenSet* s = CoopBossBeaten::ForRoom(room);
        REQUIRE(s != nullptr);
        const std::string scene(CoopBoss::RoomByIndex(room)->scene);
        Flags f = Alive(*s);
        const std::vector<std::uint8_t> beaten{room};
        bool runs = true;
        const std::function<bool(std::uint8_t)> death = [&](std::uint8_t r) { return r == room && runs; };
        Apply a;
        CHECK(a.Check(scene, true, beaten, std::ref(f), kNear, death).empty());  // our death may run: D9
        runs = false;
        const std::vector<Write> w = a.Check(scene, true, beaten, std::ref(f), kNear, death);
        CHECK(w.size() == s->bools.size() + 1);
        CHECK(std::all_of(w.begin(), w.end(), [&](const Write& x) { return x.room == room && !x.revert; }));
        CHECK(a.Check(scene, true, beaten, std::ref(f), kNear, death).empty());  // once per scene load
        // Our own death ran there (its setting wrote the set): nothing left to give.
        Flags played = f;
        for (const auto& b : s->bools) {
            played.v[b.hash] = b.value ? 1 : 0;
        }
        played.v[s->quest] = s->step;
        Apply c;
        CHECK(c.Check(scene, true, beaten, std::ref(played), kNear, death).empty());
    }
}

TEST_CASE("boss beaten: with no death_here the area still waits, a reset's put-back too") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    Flags f = Alive(s);
    Apply a;
    CHECK(a.Check(deku, true, std::vector<std::uint8_t>{0}, std::ref(f), kNear).empty());
    Flags beatenFlags = BeatenThenReset(s, s.below.back());
    Apply r;
    r.HostReset(true);
    CHECK(r.Check(deku, true, {}, std::ref(beatenFlags), kNear).empty());
    CHECK_FALSE(r.Check(deku, true, {}, std::ref(beatenFlags), kAway).empty());
}

TEST_CASE("boss beaten: the host reloads before the warp: a guest in the boss room loses the warp too (row 159)") {
    // Row 159 (0.11.6, Gohma): the host beat her with the guests, then loaded its save from before the fight. Its
    // FLAG_RESET put the shared quest back (her room's logic showed her again, live) while the guests' own
    // Gohma_DefeatBoss stayed (the put-back waited for a walk out of the room): the warp AND Gohma, the host with
    // neither warp nor kill. Now, in the area once no death of ours can run, the Bools go back there too: every game
    // fights her again, as the host's save has it. Every boss whose quest the host's save sets.
    int shared = 0;
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        CAPTURE(set.boss);
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room);
        if (!Shared(set) || room == nullptr) {
            continue;
        }
        ++shared;
        const std::string dungeon(room->scene);
        Flags f = BeatenThenReset(set, set.below.back());
        bool runs = true;
        const std::function<bool(std::uint8_t)> death = [&](std::uint8_t r) { return r == set.room && runs; };
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kNear, death).empty());  // our own death event still plays
        runs = false;
        const std::vector<Write> w = a.Check(dungeon, true, {}, std::ref(f), kNear, death);
        REQUIRE_FALSE(w.empty());
        CHECK(std::all_of(w.begin(), w.end(), [](const Write& x) { return x.revert && !x.is_enum; }));
        for (const auto& b : set.bools) {
            const std::string_view name(b.name);
            CAPTURE(name);
            const bool written =
                std::any_of(w.begin(), w.end(), [&](const Write& x) { return x.hash == b.hash; });
            if (b.value && !name.ends_with("_BossIn")) {
                CHECK(written);  // the warp's flag (Gohma_DefeatBoss) and the death's events: alive again
            } else if (b.value) {
                CHECK_FALSE(written);  // the intro stays
            }
        }
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kNear, death).empty());  // once
    }
    CHECK(shared == 8);
}

TEST_CASE("boss beaten: row 159, a host save that kept the kill or a boss beaten again leaves the guest's room") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    const std::function<bool(std::uint8_t)> none = [](std::uint8_t) { return false; };
    {  // the host's save has her beaten (its quest past DefeatBoss): the warp stays for everyone
        Flags f = BeatenThenReset(s, s.step);
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(deku, true, {}, std::ref(f), kNear, none).empty());
        CHECK(a.Check(deku, true, {}, std::ref(f), kAway, none).empty());
    }
    {  // beaten again since the reset (a proven death in the record): nothing goes back
        Flags f = BeatenThenReset(s, s.step);
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(deku, true, std::vector<std::uint8_t>{0}, std::ref(f), kNear, none).empty());
    }
    {  // unshared quests (LICHII_COOP_QUESTS=0): each game's own boss, nothing goes back
        Flags f = BeatenThenReset(s, s.below.back());
        Apply a;
        a.HostReset(false);
        CHECK(a.Check(deku, true, {}, std::ref(f), kNear, none).empty());
    }
}

TEST_CASE("boss beaten: solo and co-op idle stay unchanged in the boss's room (row 136)") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    const std::function<bool(std::uint8_t)> none = [](std::uint8_t) { return false; };
    Flags f = Alive(s);
    Apply a;
    CHECK(a.Check(deku, true, {}, std::ref(f), kNear, none).empty());  // empty record: nothing
    CHECK(a.Check(deku, true, {}, std::ref(f), kAway, none).empty());
}

namespace {

std::uint16_t Bit(std::uint8_t room) {
    return static_cast<std::uint16_t>(1u << room);
}


const Write* EnumWrite(const std::vector<Write>& w, std::uint32_t quest) {
    const auto it = std::find_if(w.begin(), w.end(), [&](const Write& x) { return x.is_enum && x.hash == quest; });
    return it == w.end() ? nullptr : &*it;
}

} // namespace

TEST_CASE("boss beaten: BOSS_ALIVE, quests not shared (LICHII_COOP_QUESTS=0): quest and Bools back (row 159)") {
    // B #38: Morpha, Bongo Bongo and Twinrova (SageOfWater, SageOfShadow, SageOfSpirit: not in the host's
    // FLAG_RESET) stayed beaten in a guest's game while the host fought them again, and their rooms make the boss,
    // the warp and the container from that quest (romfs Logic: WaterTemple_Level_Room_23, ShadowTemple_Level_Room_
    // B3FB4F_Q, SpiritTemple_Level_Room_34), the container's taken key back to 0 with the host's save: a second
    // container. Now the quest goes back to the fight's step with its Bools: no warp, no container, the boss again.
    int own = 0;
    for (std::uint8_t room = 0; room < 8; ++room) {
        const BeatenSet* set = CoopBossBeaten::ForRoom(room);
        REQUIRE(set != nullptr);
        CAPTURE(set->boss);
        ++own;  // every boss's quest is each game's own with the quests off
        const std::string dungeon(CoopBoss::RoomByIndex(room)->scene);
        Flags f = BeatenThenReset(*set, set->step);
        bool runs = true;
        const std::function<bool(std::uint8_t)> death = [&](std::uint8_t r) { return r == room && runs; };
        Apply a;
        a.HostAlive(Bit(room), Bit(room), false);
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kNear, death).empty());  // our own death may still run
        runs = false;
        const std::vector<Write> w = a.Check(dungeon, true, {}, std::ref(f), kNear, death);
        const Write* quest = EnumWrite(w, set->quest);
        REQUIRE(quest != nullptr);
        CHECK(quest->revert);
        // Row 1949: the step before the fight (its own appear event sets the fight's step), not the fight's own
        // step: that one outside the boss room arms the game's no-escape box. The boss is there again either way.
        CHECK(quest->value == CoopQuests::OutOfFight(set->quest, set->below.back()));
        CHECK(std::find(set->below.begin(), set->below.end(), quest->value) != set->below.end());
        if (CoopQuests::Find(set->quest) != nullptr) CHECK(quest->value != set->below.back());
        for (const auto& b : set->bools) {
            const std::string_view name(b.name);
            CAPTURE(name);
            const bool written = std::any_of(w.begin(), w.end(), [&](const Write& x) {
                return !x.is_enum && x.hash == b.hash && x.revert && x.value == 0;
            });
            CHECK(written == (b.value && !name.ends_with("_BossIn")));
        }
        CHECK(a.Check(dungeon, true, {}, std::ref(f), kNear, death).empty());  // once
    }
    CHECK(own == 8);  // Gohma .. Twinrova (Morpha, Bongo Bongo, Twinrova also with the quests on until fix-quests-sage-sync)
}

TEST_CASE("boss beaten: BOSS_ALIVE leaves a boss alive in ours, a quest gone on past it, a boss beaten again") {
    const BeatenSet* morpha = CoopBossBeaten::ForRoom(5);
    REQUIRE(morpha != nullptr);
    // SageOfWater is shared since fix-quests-sage-sync (HostReset's): BOSS_ALIVE rewinds it with the quests off.
    const std::string water(CoopBoss::RoomByIndex(5)->scene);
    {  // alive in our save too: nothing
        Flags f = Alive(*morpha);
        Apply a;
        a.HostAlive(Bit(5), Bit(5), false);
        CHECK(a.Check(water, true, {}, std::ref(f), kAway).empty());
    }
    {  // our quest went on past the boss (the warp, the sage): ours stays
        Flags f = BeatenThenReset(*morpha, 0x12345678u);
        Apply a;
        a.HostAlive(Bit(5), Bit(5), false);
        CHECK(a.Check(water, true, {}, std::ref(f), kAway).empty());
    }
    {  // beaten again since (a proven death in the record): nothing goes back
        Flags f = BeatenThenReset(*morpha, morpha->step);
        Apply a;
        a.HostAlive(Bit(5), Bit(5), false);
        CHECK(a.Check(water, true, std::vector<std::uint8_t>{5}, std::ref(f), kAway).empty());
    }
    {  // the host's save has it beaten (known, not alive), or never read: nothing
        Flags f = BeatenThenReset(*morpha, morpha->step);
        Apply a;
        a.HostAlive(Bit(5), 0, true);
        CHECK(a.Check(water, true, {}, std::ref(f), kAway).empty());
        a.HostAlive(0, 0, true);
        CHECK(a.Check(water, true, {}, std::ref(f), kAway).empty());
    }
    {  // a shared quest's boss (Gohma) is HostReset's, never BOSS_ALIVE's while the quests are shared
        const BeatenSet& g = Gohma();
        Flags f = BeatenThenReset(g, g.step);
        Apply a;
        a.HostAlive(Bit(0), Bit(0), true);
        CHECK(a.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway).empty());
        // LICHII_COOP_QUESTS=0: every quest is each game's own, so BOSS_ALIVE rewinds it too
        Apply b;
        b.HostAlive(Bit(0), Bit(0), false);
        const std::vector<Write> w = b.Check(std::string("KokiriForest"), true, {}, std::ref(f), kAway);
        const Write* quest = EnumWrite(w, g.quest);
        REQUIRE(quest != nullptr);
        CHECK(quest->value == coop::protocol::flag_hash("MeetBoss"));  // row 1949, A256: before her room, not in it
    }
    {  // Reset (out of the session) drops it
        Flags f = BeatenThenReset(*morpha, morpha->step);
        Apply a;
        a.HostAlive(Bit(5), Bit(5), false);
        a.Reset();
        CHECK(a.Check(water, true, {}, std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: BOSS_ALIVE for Ganondorf and Ganon waits out the end sequence, one quest write, the earlier") {
    const BeatenSet* dorf = CoopBossBeaten::ForRoom(8);
    const BeatenSet* ganon = CoopBossBeaten::ForRoom(9);
    REQUIRE(dorf != nullptr);
    REQUIRE(ganon != nullptr);
    REQUIRE(dorf->quest == ganon->quest);
    Flags f;
    for (const auto& b : dorf->bools) {
        f.v[b.hash] = 1;
    }
    for (const auto& b : ganon->bools) {
        f.v[b.hash] = 1;
    }
    f.v[ganon->quest] = ganon->step;  // Complete: both beaten in ours
    Apply a;
    a.HostAlive(Bit(8) | Bit(9), Bit(8) | Bit(9), true);  // both alive in the host's save
    CHECK(a.Check(std::string("CrumblingGanonCastle"), true, {}, std::ref(f), kAway).empty());
    CHECK(a.Check(std::string("FinalBattleField"), true, {}, std::ref(f), kAway).empty());
    const std::vector<Write> w = a.Check(std::string("HyruleField"), true, {}, std::ref(f), kAway);
    CHECK(std::count_if(w.begin(), w.end(), [](const Write& x) { return x.is_enum; }) == 1);
    const Write* quest = EnumWrite(w, dorf->quest);
    REQUIRE(quest != nullptr);
    CHECK(quest->value == CoopQuests::OutOfFight(dorf->quest, dorf->below.back()));  // before Ganondorf's fight, not only Ganon's
    // Only Ganon alive in the host's save (it beat Ganondorf): back to before Ganon's death.
    Apply b;
    b.HostAlive(Bit(8) | Bit(9), Bit(9), true);
    const std::vector<Write> w2 = b.Check(std::string("HyruleField"), true, {}, std::ref(f), kAway);
    const Write* q2 = EnumWrite(w2, ganon->quest);
    REQUIRE(q2 != nullptr);
    CHECK(q2->value == ganon->below.back());
    // Ganondorf alive in the host's, ours mid Ganon (a step after Ganondorf's death, before Complete): back too.
    Flags mid = f;
    mid.v[ganon->quest] = ganon->below.back();
    Apply c;
    c.HostAlive(Bit(8) | Bit(9), Bit(8) | Bit(9), true);
    const std::vector<Write> w3 = c.Check(std::string("HyruleField"), true, {}, std::ref(mid), kAway);
    const Write* q3 = EnumWrite(w3, dorf->quest);
    REQUIRE(q3 != nullptr);
    CHECK(q3->value == CoopQuests::OutOfFight(dorf->quest, dorf->below.back()));
}

TEST_CASE("boss beaten: the host's AliveInSave reads each boss's quest (row 159)") {
    Flags f;
    for (const BeatenSet& s : CoopBossBeaten::Sets()) {
        f.v[s.quest] = s.step;  // all beaten
    }
    const BeatenSet* morpha = CoopBossBeaten::ForRoom(5);
    f.v[morpha->quest] = morpha->below.back();  // Morpha alive
    const CoopBossBeaten::AliveBits bits = CoopBossBeaten::AliveInSave(std::ref(f));
    CHECK(bits.known == coop::protocol::kBossAliveMask);
    CHECK(bits.alive == Bit(5));
    // Ganondorf and Ganon share Defeat_Ganon: Complete beats both; Step05 holds both alive.
    const BeatenSet* dorf = CoopBossBeaten::ForRoom(8);
    f.v[dorf->quest] = dorf->below.back();
    CHECK(CoopBossBeaten::AliveInSave(std::ref(f)).alive == (Bit(5) | Bit(8) | Bit(9)));
    // Unread: not known, never alive.
    Flags none;
    const CoopBossBeaten::AliveBits empty = CoopBossBeaten::AliveInSave(std::ref(none));
    CHECK(empty.known == 0);
    CHECK(empty.alive == 0);
}

TEST_CASE("boss beaten: the record drops the bosses BOSS_ALIVE says are alive") {
    CoopBossBeaten::Record r;
    CHECK(r.Add(5));
    CHECK(r.Add(0));
    r.Remove(Bit(5));
    CHECK(r.Rooms() == std::vector<std::uint8_t>{0});
    r.Remove(0);
    CHECK(r.Rooms() == std::vector<std::uint8_t>{0});
    // What died this session outlives the host's reset (Clear), not the session (ForgetSession).
    CHECK(r.SeenMask() == (Bit(0) | Bit(5)));
    r.Clear();
    CHECK(r.Rooms().empty());
    CHECK(r.SeenMask() == (Bit(0) | Bit(5)));
    CHECK(r.Add(5));  // beaten again after the reset
    r.ForgetSession();
    CHECK(r.Rooms().empty());
    CHECK(r.SeenMask() == 0);
}

TEST_CASE("boss beaten: the host alive box keeps the newest, once") {
    CoopBossBeaten::HostAliveBox box;
    CHECK_FALSE(box.Take());
    box.Put(coop::protocol::BossAlive{1, 0x0020, 0x0020});
    box.Put(coop::protocol::BossAlive{1, 0x0060, 0x0040});
    const auto m = box.Take();
    REQUIRE(m);
    CHECK(m->alive == 0x0040);
    CHECK_FALSE(box.Take());
    box.Put(coop::protocol::BossAlive{1, 1, 1});
    box.Clear();
    CHECK_FALSE(box.Take());
}

namespace {

// The game's flags as the hook sees them: GameFlagStore reads Bools (and Ints, shared UInts) but no Enum; the game's
// Enum getter reads the quests. Writes counted per kind.
struct GameFlagsSeen {
    Flags bools;
    Flags enums;
    int bool_writes = 0;
    int enum_writes = 0;
    CoopBossBeaten::GameIo Io() {
        return CoopBossBeaten::GameIo{
            [this](std::uint32_t h) { return bools(h); },
            [this](std::uint32_t h) { return enums(h); },
            [this](std::uint32_t h, bool v) {
                ++bool_writes;
                bools.v[h] = v ? 1 : 0;
                return true;
            },
            [this](std::uint32_t h, std::uint32_t v) {
                ++enum_writes;
                enums.v[h] = v;
                return true;
            }};
    }
    // What the hook read before (the flag store alone): no quest.
    std::function<std::optional<std::uint32_t>(std::uint32_t)> StoreOnly() {
        return [this](std::uint32_t h) { return bools(h); };
    }
};

GameFlagsSeen Seen(const Flags& f, const BeatenSet& s) {
    GameFlagsSeen g;
    for (const auto& [h, v] : f.v) {
        (h == s.quest ? g.enums : g.bools).v[h] = v;
    }
    return g;
}

const char* Elsewhere(const BeatenSet& s) {
    return s.room == 8 || s.room == 9 ? "KakarikoVillage" : "Graveyard_Child";
}

} // namespace

TEST_CASE("boss beaten: the host's own save load clears the record when the save is in, a guest's and Try Again not") {
    CHECK(CoopBossBeaten::OwnLoadClears(true, true, false));
    CHECK_FALSE(CoopBossBeaten::OwnLoadClears(true, true, true));    // Game Over's Try Again: the group's values back
    CHECK_FALSE(CoopBossBeaten::OwnLoadClears(false, true, false));  // a guest's load: the group's set reaches it
    CHECK_FALSE(CoopBossBeaten::OwnLoadClears(true, false, false));  // no save load
}

TEST_CASE("boss beaten: row 159 run 022754, the idle host loads its save after a guest beat the boss: nothing given") {
    // The host (not in the fight) loaded its save after B killed Gohma. The save was in at once, the FLAG_RESET only
    // when the load window ended; in between the new scene (Graveyard_Child) was read and Apply gave the host
    // Gohma's beaten set. Now the record is cleared when the save is in: every boss, any scene of the new save.
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        CAPTURE(set.boss);
        CoopBossBeaten::Record r;
        r.Add(set.room);
        Flags f = Alive(set);
        Apply a;
        CHECK(a.Check(std::nullopt, false, r.Rooms(), std::ref(f), kAway).empty());  // loading
        if (CoopBossBeaten::OwnLoadClears(true, true, false)) {
            r.Clear();  // the save is in
        }
        CHECK(a.Check(std::string(Elsewhere(set)), true, r.Rooms(), std::ref(f), kAway).empty());
        if (const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room)) {
            CHECK(a.Check(std::nullopt, false, r.Rooms(), std::ref(f), kAway).empty());
            CHECK(a.Check(std::string(room->scene), true, r.Rooms(), std::ref(f), kAway).empty());
        }
        // A guest's own load keeps the record: its new scene gets the set (the group beat it).
        CoopBossBeaten::Record g;
        g.Add(set.room);
        Apply b;
        CHECK_FALSE(b.Check(std::string(Elsewhere(set)), true, g.Rooms(), std::ref(f), kAway).empty());
    }
}

TEST_CASE("boss beaten: the quests are Enums: read and written through the game's Enum getter and setter (row 159)") {
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        CAPTURE(set.boss);
        GameFlagsSeen g = Seen(Alive(set), set);
        const CoopBossBeaten::GameIo io = g.Io();
        CHECK(CoopBossBeaten::Read(io, set.quest) == set.below.back());
        CHECK_FALSE(g.StoreOnly()(set.quest));  // the flag store alone: never read
        for (const auto& b : set.bools) {
            CHECK(CoopBossBeaten::Read(io, b.hash) == (b.value ? 0u : 1u));
        }
        // The beaten set given: the quest step through the Enum setter, the Bools through the store.
        Apply a;
        const auto read = [&](std::uint32_t h) { return CoopBossBeaten::Read(io, h); };
        const std::vector<std::uint8_t> beaten{set.room};
        const std::vector<Write> w = a.Check(std::string(Elsewhere(set)), true, beaten, read, kAway);
        REQUIRE(std::any_of(w.begin(), w.end(), [&](const Write& x) { return x.is_enum && x.hash == set.quest; }));
        for (const Write& x : w) {
            CHECK(CoopBossBeaten::WriteTo(io, x));
        }
        CHECK(g.enums(set.quest) == set.step);
        CHECK(g.enum_writes == 1);
        CHECK(g.bool_writes == static_cast<int>(w.size()) - 1);
        CHECK_FALSE(g.bools(set.quest));  // never as a Bool
    }
    // A Bool write of a value past 1 is refused; nothing to write with: false.
    GameFlagsSeen g;
    CHECK_FALSE(CoopBossBeaten::WriteTo(g.Io(), Write{0, 1, false, 2, "x"}));
    CHECK_FALSE(CoopBossBeaten::WriteTo(CoopBossBeaten::GameIo{}, Write{0, 1, true, 2, "x"}));
    CHECK_FALSE(CoopBossBeaten::Read(CoopBossBeaten::GameIo{}, 1));
}

TEST_CASE("boss beaten: with the quests read, the host sends BOSS_ALIVE and the guest's put-back runs (row 159)") {
    // Run 022754: the host never logged 'our save holds bosses' (AliveInSave read no quest through the store) and
    // the guest's HostReset put-back waited for its quest to read, for ever. Through Read both run.
    GameFlagsSeen host;
    for (const BeatenSet& s : CoopBossBeaten::Sets()) {
        host.enums.v[s.quest] = s.below.back();  // all alive in the host's save
    }
    CHECK(CoopBossBeaten::AliveInSave(host.StoreOnly()).known == 0);  // before: nothing to send
    const CoopBossBeaten::GameIo hio = host.Io();
    const CoopBossBeaten::AliveBits bits =
        CoopBossBeaten::AliveInSave([&](std::uint32_t h) { return CoopBossBeaten::Read(hio, h); });
    CHECK(bits.known == coop::protocol::kBossAliveMask);
    CHECK(bits.alive != 0);
    // The guest: Gohma beaten in its game, the host's FLAG_RESET put the shared quest back; in the boss room once no
    // death of ours can run.
    const BeatenSet& set = Gohma();
    const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room);
    REQUIRE(room != nullptr);
    Flags beaten;
    for (const auto& b : set.bools) {
        beaten.v[b.hash] = b.value ? 1 : 0;
    }
    beaten.v[set.quest] = set.below.back();
    GameFlagsSeen guest = Seen(beaten, set);
    const std::function<bool(std::uint8_t)> no_death = [](std::uint8_t) { return false; };
    Apply before;
    before.HostReset(true);
    for (int i = 0; i < 3; ++i) {
        CHECK(before.Check(std::string(room->scene), true, {}, guest.StoreOnly(), kNear, no_death).empty());
    }
    const CoopBossBeaten::GameIo gio = guest.Io();
    Apply after;
    after.HostReset(true);
    const std::vector<Write> w = after.Check(std::string(room->scene), true, {},
                                             [&](std::uint32_t h) { return CoopBossBeaten::Read(gio, h); }, kNear,
                                             no_death);
    REQUIRE_FALSE(w.empty());
    for (const Write& x : w) {
        CHECK(CoopBossBeaten::WriteTo(gio, x));
    }
    for (const auto& b : set.bools) {
        if (b.value && !std::string_view(b.name).ends_with("_BossIn")) {
            CAPTURE(b.name);
            CHECK(guest.bools(b.hash) == 0u);  // Gohma_DefeatBoss and her death's events: alive again (no warp)
        }
    }
}

TEST_CASE("boss beaten: the host's step reaching our quest a frame after its reset still puts the Bools back (row 159)") {
    // Run 20261120-034533: the guest read its quest in the frame the reset was seen, still at the beaten step (the
    // host's step comes through the flag watcher's store a moment later): the put-back was dropped there, the warp
    // stayed while the shared quest made Gohma again. Now it waits until the quest reads alive. Every shared boss.
    for (const BeatenSet& set : CoopBossBeaten::Sets()) {
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(set.room);
        if (!Shared(set) || room == nullptr) {
            continue;
        }
        CAPTURE(set.boss);
        Flags f = BeatenThenReset(set, set.step);  // the reset seen, our quest not yet moved back
        const std::function<bool(std::uint8_t)> no_death = [](std::uint8_t) { return false; };
        Apply a;
        a.HostReset(true);
        CHECK(a.Check(std::string(room->scene), true, {}, std::ref(f), kNear, no_death).empty());
        const std::vector<std::string> notes = a.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(),
                          [](const std::string& n) { return n.find("its quest reads beaten") != std::string::npos; }));
        CHECK(a.Check(std::string(room->scene), true, {}, std::ref(f), kNear, no_death).empty());
        CHECK(a.TakeNotes().empty());  // once
        f.v[set.quest] = set.below.back();  // the host's step arrives
        const std::vector<Write> w = a.Check(std::string(room->scene), true, {}, std::ref(f), kNear, no_death);
        REQUIRE_FALSE(w.empty());
        CHECK(std::all_of(w.begin(), w.end(), [](const Write& x) { return x.revert && !x.is_enum; }));
        CHECK(a.Check(std::string(room->scene), true, {}, std::ref(f), kNear, no_death).empty());  // once
    }
    // A host save that really has the boss beaten: nothing written, however long.
    const BeatenSet& g = Gohma();
    Flags kept = BeatenThenReset(g, g.step);
    Apply b;
    b.HostReset(true);
    for (int i = 0; i < 5; ++i) {
        CHECK(b.Check(std::string("KokiriForest"), true, {}, std::ref(kept), kAway).empty());
    }
}

TEST_CASE("boss beaten: U14 an area wait with no end of its own is named and ends, a playing event waits longer") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    const std::vector<std::uint8_t> rec{0};
    const std::function<bool(std::uint8_t)> held = [](std::uint8_t) { return true; };
    const auto has = [](const std::vector<std::string>& notes, std::string_view part) {
        return std::any_of(notes.begin(), notes.end(),
                           [&](const std::string& n) { return n.find(part) != std::string::npos; });
    };
    constexpr std::uint64_t t0 = 1'000'000;
    {  // a hold that may last for ever (the boss director's own state): given at kHoldGiveUpUs, named
        const std::function<CoopBossBeaten::WaitWhy(std::uint8_t)> why = [](std::uint8_t) {
            return CoopBossBeaten::WaitWhy{"an outro_start of it not yet taken by the boss director", false};
        };
        Flags f = Alive(s);
        Apply a;
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0, why).empty());
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kHoldGiveUpUs - 1, why).empty());
        CHECK(a.TakeNotes().empty());  // a normal kill's wait says nothing
        const std::vector<Write> w = a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kHoldGiveUpUs, why);
        CHECK_FALSE(w.empty());
        const std::vector<std::string> notes = a.TakeNotes();
        CHECK(has(notes, "outro_start of it not yet taken"));
        CHECK(has(notes, "given now"));
        CHECK(has(notes, "flag writes given here"));
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kHoldGiveUpUs + 1, why).empty());  // once
    }
    {  // an event playing in our game (the death cutscene): named at kWaitNoteUs, given only at kEventGiveUpUs
        const std::function<CoopBossBeaten::WaitWhy(std::uint8_t)> why = [](std::uint8_t) {
            return CoopBossBeaten::WaitWhy{"an event playing in our game", true};
        };
        Flags f = Alive(s);
        Apply a;
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0, why).empty());
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kWaitNoteUs, why).empty());
        CHECK(has(a.TakeNotes(), "has waited 15 s in its area on: an event playing in our game"));
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kEventGiveUpUs - 1, why).empty());
        CHECK_FALSE(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kEventGiveUpUs, why).empty());
    }
    {  // the hold ends between: the clock starts again at the next wait; no clock (now 0): waits for ever
        Flags f = Alive(s);
        Apply a;
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0).empty());
        CHECK(a.Check(deku, true, rec, std::ref(f), kAway, held, t0 + 1).size() > 0);  // walked out: given there
        Apply b;
        for (std::uint64_t t = 0; t < 3; ++t) {
            CHECK(b.Check(deku, true, rec, std::ref(f), kNear, held, 0).empty());
        }
        CHECK(b.Check(deku, true, rec, std::ref(f), kNear, held, 0).empty());
    }
    {  // our own kill (the set already matches): no "flag writes given here" line
        Flags f = Alive(s);
        for (const auto& b : s.bools) {
            f.v[b.hash] = b.value ? 1 : 0;
        }
        f.v[s.quest] = s.step;
        Apply a;
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, [](std::uint8_t) { return false; }, t0).empty());
        CHECK_FALSE(has(a.TakeNotes(), "flag writes given here"));
    }
}

TEST_CASE("boss beaten: U14 r3 the limit counts from when ONE hold began, never from the first wait frame") {
    const BeatenSet& s = Gohma();
    const std::string deku(CoopBoss::RoomByIndex(0)->scene);
    const std::vector<std::uint8_t> rec{0};
    const std::function<bool(std::uint8_t)> held = [](std::uint8_t) { return true; };
    const auto has = [](const std::vector<std::string>& notes, std::string_view part) {
        return std::any_of(notes.begin(), notes.end(),
                           [&](const std::string& n) { return n.find(part) != std::string::npos; });
    };
    constexpr std::uint64_t t0 = 1'000'000;
    constexpr std::uint64_t kS = 1'000'000;
    const CoopBossBeaten::WaitWhy playing{"an event playing in our game", true};
    const CoopBossBeaten::WaitWhy director{"its death event the boss director still holds", false};
    const CoopBossBeaten::WaitWhy asked{"our ask for the next part of its death", false};
    {  // a 40 s death event, then the director's last tick (1 frame of a no-end hold): nothing given; 15 s of it: given
        CoopBossBeaten::WaitWhy now = playing;
        const std::function<CoopBossBeaten::WaitWhy(std::uint8_t)> why = [&](std::uint8_t) { return now; };
        Flags f = Alive(s);
        Apply a;
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0, why).empty());
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + 40 * kS, why).empty());
        now = director;  // the event ended this frame; Director::Tick runs after Check: its event_ is a tick late
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + 40 * kS + 16'667, why).empty());
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + 40 * kS + 2 * 16'667, why).empty());
        CHECK_FALSE(has(a.TakeNotes(), "given now"));
        CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + 40 * kS + 16'667 + Apply::kHoldGiveUpUs - 1, why)
                  .empty());
        const std::vector<Write> w =
            a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + 40 * kS + 16'667 + Apply::kHoldGiveUpUs, why);
        CHECK_FALSE(w.empty());
        const std::vector<std::string> notes = a.TakeNotes();
        CHECK(has(notes, "waited 15 s in its area on: its death event the boss director still holds (no end of its own) "
                         "(55 s in all): given now"));
    }
    {  // Twinrova: Koume/Kotake's event, a short director hold, our ask, the SageOfSpirit_BossChange event, a lag tick:
       // every part well past 15 s in all, none given mid-sequence; the sequence's end leaves no hold: no wait
        CoopBossBeaten::WaitWhy now = playing;
        const std::function<CoopBossBeaten::WaitWhy(std::uint8_t)> why = [&](std::uint8_t) { return now; };
        Flags f = Alive(s);
        Apply a;
        std::uint64_t t = t0;
        const auto step = [&](const CoopBossBeaten::WaitWhy& hold, std::uint64_t for_us) {
            now = hold;
            for (std::uint64_t end = t + for_us; t <= end; t += kS / 2) {
                CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t, why).empty());
            }
        };
        step(playing, 30 * kS);
        step(director, 10 * kS);
        step(asked, 3 * kS);
        step(playing, 60 * kS);
        step(director, 14 * kS);
        step(playing, 89 * kS);
        CHECK_FALSE(has(a.TakeNotes(), "given now"));
        CHECK_FALSE(a.Check(deku, true, rec, std::ref(f), kNear, [](std::uint8_t) { return false; }, t, why).empty());
    }
    {  // the same hold the whole time still ends at its own limit (no restart while it stays)
        const std::function<CoopBossBeaten::WaitWhy(std::uint8_t)> why = [&](std::uint8_t) { return director; };
        Flags f = Alive(s);
        Apply a;
        for (std::uint64_t t = t0; t < t0 + Apply::kHoldGiveUpUs; t += kS) {
            CHECK(a.Check(deku, true, rec, std::ref(f), kNear, held, t, why).empty());
        }
        CHECK_FALSE(a.Check(deku, true, rec, std::ref(f), kNear, held, t0 + Apply::kHoldGiveUpUs, why).empty());
    }
}

TEST_CASE("boss beaten: the host's BOSS_ALIVE stays due until a send is taken, newest bits, once (row 669)") {
    using Step = CoopBossBeaten::AliveDue::Step;
    CoopBossBeaten::AliveDue due;
    int sends = 0;
    CoopBossBeaten::AliveBits sent_bits{};
    const auto refuse = [&](const CoopBossBeaten::AliveBits&) { ++sends; return false; };
    const auto take = [&](const CoopBossBeaten::AliveBits& b) { ++sends; sent_bits = b; return true; };
    CHECK(due.Try({0x3ff, 0x3fe}, take) == Step::none);  // never due (a guest, Try Again, solo)
    CHECK(sends == 0);
    due.Arm();
    CHECK(due.Try({0, 0}, take) == Step::none);  // no quest reads yet: waits
    CHECK(sends == 0);
    CHECK(due.Try({0x3ff, 0x3fe}, refuse) == Step::refused_first);  // the drop: said once
    CHECK(due.Try({0x3ff, 0x3fe}, refuse) == Step::refused_again);
    CHECK(due.Due());
    due.Arm();  // a second save load before the first went: one send
    CHECK(due.Try({0x3ff, 0x2fe}, take) == Step::sent);
    CHECK(sent_bits.known == 0x3ff);
    CHECK(sent_bits.alive == 0x2fe);  // the newest bits
    CHECK_FALSE(due.Due());
    const int before = sends;
    CHECK(due.Try({0x3ff, 0x2fe}, take) == Step::none);  // never twice
    CHECK(sends == before);
    due.Arm();
    due.Drop();  // left, or no longer host
    CHECK(due.Try({0x3ff, 0x3fe}, take) == Step::none);
}

// Row 1949: a save holding a dungeon quest's fight step (shared into it by an older build, kept by the host's
// autosave) is put at the step before the fight, or at the step the death sets when its death or outro played here.
TEST_CASE("boss beaten: fix-boss-retry-cannot-exit-0152: a fight the manager kept over a save load goes to the save's step") {
    using Step = std::optional<std::uint32_t>;
    int checked = 0;
    for (std::uint8_t room = 0; room < 8; ++room) {
        const BeatenSet* set = CoopBossBeaten::ForRoom(room);
        REQUIRE(set != nullptr);
        CAPTURE(set->boss);
        if (CoopQuests::Find(set->quest) == nullptr) continue;
        const std::uint32_t fight = set->below.back();
        const std::uint32_t before = CoopQuests::OutOfFight(set->quest, fight);
        REQUIRE(before != fight);
        ++checked;
        // Try Again at the boss: the save is the autosave from before the fight, the manager still in the fight.
        CHECK(CoopBossBeaten::KeptFightStep(set->quest, before, fight) == Step(before));
        // A later save (the death's step) loaded from inside the fight: the save's too.
        if (CoopQuests::OutOfFight(set->quest, set->step) == set->step) {
            CHECK(CoopBossBeaten::KeptFightStep(set->quest, set->step, fight) == Step(set->step));
        }
        // They agree; the manager is in no fight; the save holds the fight (SavedFightStep's case); unread; no step.
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, before, before));
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, fight, fight));
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, fight, before));
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, std::nullopt, fight));
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, before, std::nullopt));
        CHECK(!CoopBossBeaten::KeptFightStep(set->quest, 0x12345678u, fight));
    }
    CHECK(checked >= 5);
    // The run's own case (game-out-A.txt 22863): Gohma, the save at GoToBossRoom, the manager at DefeatBoss. Since A256
    // that step is SavedFightStep's case (the game refuses to save there): both go to MeetBoss, after Try Again too
    // ("A256: the manager is asked out once, and Try Again is put right too").
    CHECK(!CoopBossBeaten::KeptFightStep(0x7d776b61u, coop::protocol::flag_hash("GoToBossRoom"),
                                         coop::protocol::flag_hash("DefeatBoss")));
    CHECK(!CoopBossBeaten::KeptFightStep(0xdeadbeefu, 1u, 2u));  // no quest of ours
}

TEST_CASE("boss beaten: fix-boss-retry-cannot-exit-0152: the no-escape request waits only while our load's check is open") {
    CoopBossBeaten::EndLoadCheck();
    CHECK(!CoopBossBeaten::RefuseNoEscape("OutOfNoEscapeArea", 1000));  // no load of ours: the game's own rule
    CoopBossBeaten::ArmLoadCheck(1000);
    CHECK(CoopBossBeaten::LoadCheckOpen(1000));
    CHECK(CoopBossBeaten::RefuseNoEscape("OutOfNoEscapeArea", 1000));
    CHECK(!CoopBossBeaten::RefuseNoEscape("InsideTheDekuTree_BossAppear", 1000));  // no other event
    CHECK(CoopBossBeaten::RefuseNoEscape("OutOfNoEscapeArea", 1000 + CoopBossBeaten::kLoadCheckUs - 1));
    CHECK(!CoopBossBeaten::RefuseNoEscape("OutOfNoEscapeArea", 1000 + CoopBossBeaten::kLoadCheckUs));  // never longer
    CoopBossBeaten::ArmLoadCheck(1000);
    CoopBossBeaten::EndLoadCheck();  // the quests were read, nothing kept (or it was moved out)
    CHECK(!CoopBossBeaten::LoadCheckOpen(1000));
    CHECK(!CoopBossBeaten::RefuseNoEscape("OutOfNoEscapeArea", 1001));
    // The load's boot event comes after the read and before the ask: it does not end the check while the fight is kept.
    CoopBossBeaten::ArmLoadCheck(1000);
    CHECK(!CoopBossBeaten::EventEndsCheck(true, 1000));
    CHECK(CoopBossBeaten::EventEndsCheck(false, 1000));  // moved out, or nothing kept: a boss's intro ends it
    CHECK(CoopBossBeaten::EventEndsCheck(true, 1000 + CoopBossBeaten::kLoadCheckUs));
    CoopBossBeaten::EndLoadCheck();
    CHECK(CoopBossBeaten::EventEndsCheck(true, 1000));
}

TEST_CASE("boss beaten: row 1949: a save's fight step is put out of the fight") {
    for (std::uint8_t room = 0; room < 8; ++room) {
        const BeatenSet* set = CoopBossBeaten::ForRoom(room);
        REQUIRE(set != nullptr);
        CAPTURE(set->boss);
        if (CoopQuests::Find(set->quest) == nullptr) continue;
        Flags f = Alive(*set);  // the quest at the fight's step, the boss not dead here
        for (const auto& b : set->bools) f.v[b.hash] = b.value ? 0 : 1;
        const auto before = CoopBossBeaten::SavedFightStep(set->quest, std::cref(f));
        REQUIRE(before.has_value());
        CHECK(*before == CoopQuests::OutOfFight(set->quest, set->below.back()));
        CHECK(*before != set->below.back());
        // Its intro played only: still before the fight.
        for (const auto& b : set->bools) {
            if (std::string_view(b.name).ends_with("_BossIn")) f.v[b.hash] = 1;
        }
        CHECK(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)) == before);
        // Its death played in this save: the step the death sets.
        for (const auto& b : set->bools) {
            if (b.value && std::string_view(b.name).starts_with("HavePlayedEvent.") &&
                !std::string_view(b.name).ends_with("_BossIn")) {
                f.v[b.hash] = 1;
            }
        }
        CHECK(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)) == std::optional<std::uint32_t>(set->step));
        // Not at a fight step (the door, the warp): left alone; an unread quest too.
        f.v[set->quest] = *before;
        CHECK_FALSE(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)).has_value());
        f.v[set->quest] = set->step;
        CHECK_FALSE(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)).has_value());
        f.v.erase(set->quest);
        CHECK_FALSE(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)).has_value());
    }
    // Big Octo (Get_StoneOfWater Step12, no boss set of its own): the step before it.
    Flags octo;
    octo.v[0x5bca02a6u] = coop::protocol::flag_hash("Step12");
    CHECK(CoopBossBeaten::SavedFightStep(0x5bca02a6u, std::cref(octo)) ==
          std::optional<std::uint32_t>(coop::protocol::flag_hash("Step11")));
}

// A256: a save another player's step was shared into: at a step on the way to the boss where the game refuses to save.
// Put back below it; Gohma's door trap (the only setter of GoToBossRoom) is asked only while her room's ShutIn is 0.
TEST_CASE("boss beaten: A256: a save at a step that blocks saving is put before it, Gohma's door trap ready again") {
    const auto h = [](const char* s) { return coop::protocol::flag_hash(s); };
    constexpr std::uint32_t kStoneForest = 0x7d776b61u;
    constexpr std::uint32_t kSageForest = 0xa9632ccau;
    constexpr std::uint32_t kStorm = 0x7a5b9537u;
    using Hashes = std::vector<std::uint32_t>;
    const std::uint32_t shut_in = h("InsideTheDekuTree_BossArea_ShutIn");
    const std::uint32_t trap_played = h("HavePlayedEvent.InsideTheDekuTree_BossArea_ShutIn");
    struct Row {
        std::uint32_t quest;
        const char* at;
        const char* put;
    };
    for (const Row& r : {Row{kStoneForest, "GoToBossRoom", "MeetBoss"}, Row{kSageForest, "Step06_1_1", "Step06_1_0"},
                         Row{kSageForest, "Step07", "Step06_2"}, Row{kStorm, "step04", "step03"}}) {
        CAPTURE(r.at);
        Flags f;
        f.v[r.quest] = h(r.at);
        f.v[shut_in] = 1;
        f.v[trap_played] = 1;
        const auto put = CoopBossBeaten::SavedFightStep(r.quest, std::cref(f));
        CHECK(put == std::optional<std::uint32_t>(h(r.put)));
        const auto clear = CoopBossBeaten::TrapFlagsToClear(r.quest, h(r.put), std::cref(f));
        CHECK(clear == (r.quest == kStoneForest ? Hashes{shut_in, trap_played} : Hashes{}));
    }
    Flags f;
    f.v[shut_in] = 1;
    CHECK(CoopBossBeaten::TrapFlagsToClear(kStoneForest, h("GoToWarpPoint"), std::cref(f)).empty());  // beaten
    f.v[shut_in] = 0;
    CHECK(CoopBossBeaten::TrapFlagsToClear(kStoneForest, h("MeetBoss"), std::cref(f)).empty());
    f.v.erase(shut_in);
    CHECK(CoopBossBeaten::TrapFlagsToClear(kStoneForest, h("MeetBoss"), std::cref(f)).empty());  // unread

    // The host loads a save with Gohma alive, she was beaten here: her door trap is ready again too, both ways.
    const BeatenSet& g = Gohma();
    for (const bool shared : {true, false}) {
        CAPTURE(shared);
        Flags b = BeatenThenReset(g, shared ? h("MeetBoss") : g.step);
        b.v[shut_in] = 1;
        b.v[trap_played] = 1;
        Apply a;
        if (shared) {
            a.HostReset(true);
        } else {
            a.HostAlive(Bit(0), Bit(0), false);
        }
        const std::vector<Write> w = a.Check(std::string("KokiriForest"), true, {}, std::ref(b), kAway);
        for (const std::uint32_t flag : {shut_in, trap_played}) {
            CHECK(std::count_if(w.begin(), w.end(), [&](const Write& x) {
                      return x.hash == flag && !x.is_enum && x.value == 0 && x.revert;
                  }) == 1);
        }
    }
}

// A256, review: the boss's death played in this save: no beaten boss comes back, at whichever own step before her
// death the quest stands.
TEST_CASE("boss beaten: A256: a save at a step on the way to a boss who died here goes past her") {
    const auto h = [](const char* s) { return coop::protocol::flag_hash(s); };
    struct Row {
        std::uint8_t room;
        const char* at;
    };
    for (const Row& r : {Row{0, "GoToBossRoom"}, Row{3, "Step06_1_1"}, Row{3, "Step07"}}) {
        CAPTURE(r.at);
        const BeatenSet* set = CoopBossBeaten::ForRoom(r.room);
        REQUIRE(set != nullptr);
        Flags f = Alive(*set);
        for (const auto& b : set->bools) f.v[b.hash] = b.value;
        f.v[set->quest] = h(r.at);
        REQUIRE(CoopQuests::OutOfFight(set->quest, h(r.at)) != h(r.at));
        CHECK(CoopBossBeaten::SavedFightStep(set->quest, std::cref(f)) == std::optional<std::uint32_t>(set->step));
    }
}

// A256, review: the mend after a save load, the same with and without a session.
TEST_CASE("boss beaten: A256: the mend reads a load's steps once, asks on, and stops at an event") {
    const auto h = [](const char* s) { return coop::protocol::flag_hash(s); };
    constexpr std::uint32_t kStoneForest = 0x7d776b61u;
    const std::uint32_t shut_in = h("InsideTheDekuTree_BossArea_ShutIn");
    Flags f;
    CoopBossBeaten::GameIo io;
    io.read_bool = io.read_enum = std::ref(f);
    io.write_bool = [&](std::uint32_t k, bool v) { return f.v[k] = v ? 1u : 0u, true; };
    io.write_enum = [&](std::uint32_t k, std::uint32_t v) { return f.v[k] = v, true; };
    CoopBossBeaten::SavedFights mend;
    const auto at_room = [&] {
        f.v[kStoneForest] = h("GoToBossRoom");
        f.v[shut_in] = 1;
    };
    at_room();
    CHECK(mend.List(io).empty());  // no load of ours: Link is really there
    CHECK(f.v[kStoneForest] == h("GoToBossRoom"));

    f.v.clear();
    mend.Loaded();
    CHECK(mend.List(io).empty());  // nothing reads yet
    mend.Event();                  // (an event before the read ends nothing)
    at_room();
    const auto wants = mend.List(io);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].challenge == h("Get_StoneOfForest"));
    CHECK(wants[0].step == h("MeetBoss"));
    CHECK(wants[0].mend);
    CHECK(f.v[kStoneForest] == h("MeetBoss"));
    CHECK(f.v[shut_in] == 0);
    CHECK(mend.TakeNotes().size() == 1);
    CHECK(mend.List(io).size() == 1);  // the manager may not have been ready: asked again

    mend.Event();  // Link walks into her room: the step is his own now, also in a session hosted from here
    at_room();
    CHECK(mend.List(io).empty());
    CHECK(f.v[kStoneForest] == h("GoToBossRoom"));
    CHECK(f.v[shut_in] == 1);

    mend.Loaded();
    int lists = 0;
    while (!mend.List(io).empty()) ++lists;
    CHECK(lists == CoopBossBeaten::SavedFights::kTries);
}

// fix-ganondorf-navi-line-0152: a player who left Ganondorf's fight by a co-op Teleport kept Defeat_Ganon at Step05, in
// GameData, in the game's manager and in the next autosave: "You cannot target Ganondorf without Navi." at every ZL press.
TEST_CASE("boss beaten: fix-ganondorf-navi-line-0152: Ganondorf's fight step never leaves his castle or a save") {
    const auto h = [](const char* s) { return coop::protocol::flag_hash(s); };
    using Step = std::optional<std::uint32_t>;
    const std::uint32_t quest = h("Step_Defeat_Ganon");
    const std::uint32_t challenge = h("Defeat_Ganon");
    const std::uint32_t demo = h("InsideGanonCastle_IsBossAppearDemo");
    const std::uint32_t entered = h("InsideGanonCastle_IsEnterBossRoom");
    const std::uint32_t door = h("IsChainLockDoorOpen.4569037702968299446");
    CHECK(door == 0x41d7e4ceu);
    CHECK(quest == CoopQuests::kDefeatGanon);
    CHECK(challenge == CoopQuests::kDefeatGanonName);
    CHECK(CoopBossBeaten::ForRoom(8)->quest == quest);
    CHECK(h("Step05") == CoopQuests::kGanondorfFight);
    CHECK(h("Step04") == CoopQuests::kBeforeGanondorf);
    CHECK(CoopQuests::OutOfFight(quest, h("Step05")) == h("Step04"));
    for (const char* s : {"Ready", "Step04", "Step06", "Step08", "Complete"}) {
        CHECK(CoopQuests::OutOfFight(quest, h(s)) == h(s));
    }
    CHECK(CoopQuest::HeldStep(challenge, h("Step05")));

    Flags f;
    std::uint32_t manager = 0;
    CoopBossBeaten::GameIo io;
    io.read_bool = io.read_enum = std::ref(f);
    io.write_bool = [&](std::uint32_t k, bool v) { return f.v[k] = v ? 1u : 0u, true; };
    io.write_enum = [&](std::uint32_t k, std::uint32_t v) { return f.v[k] = v, true; };
    const CoopBossBeaten::SavedFights::Live live = [&](std::uint32_t c) { return c == challenge ? Step(manager) : Step(); };
    const auto fight = [&] {
        f.v.clear();
        f.v[quest] = manager = h("Step05");
        f.v[demo] = f.v[entered] = f.v[door] = 1;
        f.v[0x7d776b61u] = h("Ready");  // Get_StoneOfForest: the save's quests read
    };
    CoopBossBeaten::SavedFights mend;

    // In the fight, on the way out of the castle and with no scene read: his own.
    fight();
    for (const char* scene : {"InsideGanonCastle", "CrumblingGanonCastle", "FinalBattleField", ""}) {
        CAPTURE(scene);
        CHECK_FALSE(mend.OutsideCastle(io, scene, live));
        CHECK(f.v[quest] == h("Step05"));
    }
    // Teleported out: as a save made before the fight, the manager too; said once.
    for (const char* scene : {"KokiriForest_Child", "HyruleField_Adult"}) {
        CAPTURE(scene);
        fight();
        const auto want = mend.OutsideCastle(io, scene, live);
        REQUIRE(want);
        CHECK(want->challenge == challenge);
        CHECK(want->step == h("Step04"));
        CHECK(want->mend);
        CHECK(std::find(want->steps.begin(), want->steps.end(), h("Step05")) != want->steps.end());
        CHECK(f.v[quest] == h("Step04"));
        CHECK(f.v[demo] == 0);
        CHECK(f.v[entered] == 0);  // his door's chain back: only the event that takes it off starts his intro
        CHECK(f.v[door] == 0);
        CHECK(mend.TakeNotes().size() == 1);
        CHECK(mend.OutsideCastle(io, scene, live));  // the manager not moved yet: asked again
        manager = h("Step04");
        CHECK_FALSE(mend.OutsideCastle(io, scene, live));
        CHECK(mend.TakeNotes().empty());
    }
    // His death played in this save: the step it sets, never back before the fight.
    fight();
    f.v[h("HavePlayedEvent.Dm_InsideGanonCastle_BossOut")] = 1;
    REQUIRE(mend.OutsideCastle(io, "HyruleField_Adult", live));
    CHECK(f.v[quest] == h("Step06"));
    CHECK(mend.TakeNotes().size() == 1);
    // A write the game does not take: tried again, said once.
    mend.OutsideCastle(io, "HyruleField_Adult", live);
    fight();
    CoopBossBeaten::GameIo stuck = io;
    stuck.write_enum = [](std::uint32_t, std::uint32_t) { return true; };
    for (int i = 0; i < 5; ++i) mend.OutsideCastle(stuck, "HyruleField_Adult", live);
    CHECK(mend.TakeNotes().size() == 1);
    // The play-test bridge's own Step05 (the before-ganondorf preset) waits for its warp into the castle, then ends.
    fight();
    CoopBossBeaten::g_test_ganondorf_fight = true;
    CHECK_FALSE(mend.OutsideCastle(io, "HyruleField_Adult", live));
    CHECK(f.v[quest] == h("Step05"));
    CHECK_FALSE(mend.OutsideCastle(io, "InsideGanonCastle", live));
    CHECK(mend.OutsideCastle(io, "HyruleField_Adult", live));
    CHECK(f.v[quest] == h("Step04"));
    mend.TakeNotes();
    // Every other step is left alone.
    for (const char* s : {"NotReady", "Ready", "Step04", "Step06", "Step08", "Complete"}) {
        CAPTURE(s);
        f.v.clear();
        f.v[quest] = manager = h(s);
        CHECK_FALSE(mend.OutsideCastle(io, "HyruleField_Adult", live));
        CHECK(f.v[quest] == h(s));
    }

    // A save that holds it, loaded in the castle: put right at the load, not at Try Again.
    fight();
    mend.Loaded(true);
    CHECK(mend.List(io, live).empty());
    CHECK(f.v[quest] == h("Step05"));
    mend.Loaded();
    const auto wants = mend.List(io, live);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].step == h("Step04"));
    CHECK(f.v[quest] == h("Step04"));
    manager = h("Step04");
    CHECK(mend.List(io, live).empty());
    mend.Event();
    fight();  // his intro after that is our Link's own
    CHECK(mend.List(io, live).empty());
    CHECK(f.v[quest] == h("Step05"));

    // Both frames ask, with our Link's scene.
    std::ifstream in(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii/hook/coop_hook.cpp", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK(text.find("AddOutsideCastle(memory, base_, scene, wants);") != std::string::npos);
    CHECK(text.find("AddOutsideCastle(memory, base, scene, wants);") != std::string::npos);
}

// A256, review: alone the mend never ran, and the load waited for the next session. Both frames take the load and mend.
TEST_CASE("boss beaten: A256: the mend after a load runs with and without a session") {
    std::ifstream in(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii/hook/coop_hook.cpp", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto solo = text.find("void LocalFrameOff(");
    const auto solo_end = text.find("\n}\n", solo);
    REQUIRE(solo != std::string::npos);
    REQUIRE(solo_end != std::string::npos);
    CHECK(text.substr(solo, solo_end - solo).find("MendSavedFightsAlone(") != std::string::npos);
    const auto frame = text.substr(0, solo);
    CHECK(frame.find("NoteSavedFightsLoad();") != std::string::npos);
    CHECK(frame.find("SavedFightWants(memory, base_, true)") != std::string::npos);
    CHECK(frame.find("SavedFightWants(memory, base, false)") != std::string::npos);
}

// A256 with fix-boss-retry-cannot-exit-0152, one list for both.
TEST_CASE("boss beaten: A256: the manager is asked out once, and Try Again is put right too") {
    const auto h = [](const char* s) { return coop::protocol::flag_hash(s); };
    constexpr std::uint32_t kStoneForest = 0x7d776b61u;
    constexpr std::uint32_t kSageForest = 0xa9632ccau;
    Flags f;
    std::uint32_t manager = 0;  // Get_StoneOfForest's or SageOfForest's step in the game's ChallengeMgr
    CoopBossBeaten::GameIo io;
    io.read_bool = [](std::uint32_t) { return std::optional<std::uint32_t>(); };
    io.read_enum = std::ref(f);
    io.write_enum = [&](std::uint32_t k, std::uint32_t v) {
        f.v[k] = v;
        return true;
    };
    const CoopBossBeaten::SavedFights::Live live = [&](std::uint32_t) { return std::optional<std::uint32_t>(manager); };
    CoopBossBeaten::SavedFights mend;

    // Out once: Step07 set again by its area (no event) within the tries is our Link's own.
    f.v[kSageForest] = manager = h("Step07");
    mend.Loaded();
    CHECK(mend.Unread());
    REQUIRE(mend.List(io, live).size() == 1);
    CHECK(mend.Still(live));
    CHECK(mend.List(io, live).size() == 1);  // not taken yet: asked again
    manager = h("NotReady");
    CHECK(mend.List(io, live).size() == 1);  // not loaded yet
    manager = f.v[kSageForest];
    CHECK_FALSE(mend.Still(live));
    CHECK(mend.List(io, live).empty());
    manager = h("Step07");
    CHECK(mend.List(io, live).empty());

    // Try Again: a step at which the game refuses to save is put right, a fight step in the save is left alone.
    for (const bool retry : {true, false}) {
        CAPTURE(retry);
        f.v.clear();
        f.v[kStoneForest] = h("GoToBossRoom");
        f.v[kSageForest] = h("Step08");
        manager = h("DefeatBoss");  // the fight he died in: moved to the step the save is put at, not the save's own
        mend.Loaded(retry);
        const auto wants = mend.List(io, live, true);
        REQUIRE_FALSE(wants.empty());
        CHECK(wants[0].step == h("MeetBoss"));
        CHECK(f.v[kStoneForest] == h("MeetBoss"));
        CHECK(f.v[kSageForest] == h(retry ? "Step08" : "Step06_2"));
    }

    // The save holds a step before the fight and the manager kept the fight: only the manager moves, in a session only.
    for (const char* kept : {"DefeatBoss", "GoToBossRoom"}) {
        CAPTURE(kept);
        f.v.clear();
        f.v[kStoneForest] = h("MeetBoss");
        manager = h(kept);
        mend.Loaded(true);
        const auto wants = mend.List(io, live, true);
        REQUIRE(wants.size() == 1);
        CHECK(wants[0].step == h("MeetBoss"));
        CHECK(f.v[kStoneForest] == h("MeetBoss"));
        mend.Loaded(true);
        CHECK(mend.List(io, live).empty());
    }
}

TEST_CASE("boss beaten: Boss Shuffle, a moved boss's death never ends its home dungeon") {
    for (std::uint8_t room = 0; room < 8; ++room) {
        const BeatenSet* set = CoopBossBeaten::ForRoom(room);
        REQUIRE(set != nullptr);
        CAPTURE(set->boss);
        Flags f = Alive(*set);
        CHECK(CoopBossBeaten::Moved(room, std::ref(f)) == nullptr);  // not moved: the generated set, as ever
        const std::vector<Write> home = CoopBossBeaten::GiveNow(room, std::ref(f));
        CHECK(EnumWrite(home, set->quest) != nullptr);

        // The randomizer's flags are in this save: the boss moved.
        const std::string tag = std::array{"Gohma", "Dodongo", "Barinade", "PhantomGanon", "Volvagia", "Morpha",
                                           "BongoBongo", "Twinrova"}[room];
        const auto dead = coop::protocol::flag_hash("OOTRR_Boss" + tag + "_Dead");
        const auto done = coop::protocol::flag_hash("OOTRR_Boss" + tag + "_Done");
        f.v[dead] = f.v[done] = 0;
        const std::vector<Write> w = CoopBossBeaten::GiveNow(room, std::ref(f));
        // Its _Dead and its room's own flags, never the home quest or the home dungeon's flags.
        const auto is_home = [](std::string_view n) {
            return n == "Gohma_DefeatBoss" || n == "HavePlayedEvent.Dm_DodongoCave_BossOut" ||
                   n == "SageOfForest_IsBefore_Step08";
        };
        REQUIRE_FALSE(w.empty());
        CHECK(w.back().hash == dead);
        CHECK(w.back().value == 1);
        for (const Write& x : w) CHECK((!x.is_enum && !is_home(x.name)));
        for (const Write& x : home) {
            if (x.is_enum || is_home(x.name)) continue;
            CHECK(std::any_of(w.begin(), w.end(), [&](const Write& y) { return y.hash == x.hash && y.value == x.value; }));
        }
        const auto bit = static_cast<std::uint16_t>(1u << room);
        CHECK((CoopBossBeaten::AliveInSave(std::ref(f)).alive & bit) != 0);
        for (const Write& x : w) f.v[x.hash] = x.value;
        f.v[dead] = f.v[done] = 1;
        CHECK(CoopBossBeaten::GiveNow(room, std::ref(f)).empty());
        const auto beaten = CoopBossBeaten::AliveInSave(std::ref(f));
        CHECK((beaten.known & bit) != 0);
        CHECK((beaten.alive & bit) == 0);

        // The host loaded a save where it lives: its own two flags go back, no quest does (shared quests or not).
        for (const bool quests_shared : {true, false}) {
            Apply a;
            a.HostAlive(bit, bit, quests_shared);
            const auto back = a.Check(std::string(CoopBoss::RoomByIndex(room)->scene), true, {}, std::ref(f), kAway);
            CHECK(back.size() >= 2);
            for (const Write& x : back) CHECK((!x.is_enum && x.value == 0 && x.revert && !is_home(x.name)));
            for (const auto h : {dead, done, coop::protocol::flag_hash("Morpha_DeleteWater"),
                                 coop::protocol::flag_hash("Volvagia_TemporaryDelete")}) {
                const bool held = f(h).value_or(0) != 0;
                CHECK(std::any_of(back.begin(), back.end(), [&](const Write& x) { return x.hash == h; }) == held);
            }
        }
    }
}

TEST_CASE("boss beaten: Boss Shuffle, the put-back of a moved boss waits while the flags are unread") {
    const BeatenSet* set = CoopBossBeaten::ForRoom(0);
    REQUIRE(set != nullptr);
    Flags f = Alive(*set);
    const auto dead = coop::protocol::flag_hash("OOTRR_BossGohma_Dead");
    const auto done = coop::protocol::flag_hash("OOTRR_BossGohma_Done");
    f.v[dead] = f.v[done] = 0;
    for (const Write& x : CoopBossBeaten::GiveNow(0, std::ref(f))) f.v[x.hash] = x.value;
    f.v[dead] = f.v[done] = 1;
    const std::string scene(CoopBoss::RoomByIndex(0)->scene);
    Apply a;
    a.HostAlive(1, 1, true);
    Flags unread;
    CHECK(a.Check(scene, true, {}, std::ref(unread), kAway).empty());
    CHECK(a.Check(scene, true, {}, std::ref(f), kAway).size() >= 2);  // still waiting, given once they are read
}
