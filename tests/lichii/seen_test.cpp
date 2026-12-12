// Tests for the proof lines (lichii/hook/coop_seen.h). tools/seen_check.py reads these exact shapes; its
// test (tools/tests/test_seen_check.py) holds the same strings.
#include <doctest/doctest.h>

#include "coop_seen.h"

#include <limits>

using CoopSeen::Key;
using CoopSeen::Once;

TEST_CASE("seen: once per event, again after Forget or Clear") {
    Once once;
    const auto k = Key(2, 1, CoopSeen::Hash("Obj_Pot_A_01"));
    CHECK(once.First(k));
    for (int frame = 0; frame < 600; ++frame) {
        CHECK_FALSE(once.First(k));  // never per frame
    }
    CHECK(once.First(Key(3, 1, CoopSeen::Hash("Obj_Pot_A_01"))));  // another player: its own line
    CHECK(once.First(Key(2, 2, CoopSeen::Hash("Obj_Pot_A_01"))));  // another kind
    once.Forget(k);
    CHECK(once.First(k));
    once.Clear();
    CHECK(once.Size() == 0);
    CHECK(once.First(k));
}

TEST_CASE("seen: a full set drops its oldest key, never grows") {
    Once once;
    for (std::uint64_t i = 0; i < Once::kMax + 10; ++i) {
        CHECK(once.First(Key(1, 0, i)));
    }
    CHECK(once.Size() == Once::kMax);
    CHECK(once.First(Key(1, 0, 0)));            // the oldest went: says again
    CHECK_FALSE(once.First(Key(1, 0, Once::kMax + 9)));  // the newest is kept
}

TEST_CASE("seen: an untouched gate says nothing (solo writes no line)") {
    Once once;
    CHECK(once.Size() == 0);  // the lines are only built where another player's event lands
}

TEST_CASE("seen: the line shapes seen_check.py reads") {
    CHECK(CoopSeen::Floor("Obj_InsideTheDekuTree_FallingFloor_A_03", 6.04, 1200, 2) ==
          "seen: floor Obj_InsideTheDekuTree_FallingFloor_A_03 fell 6.0 m in 1200 ms, from p2");
    CHECK(CoopSeen::Web("Obj_InsideTheDekuTree_SpiderWeb_A_01") ==
          "seen: web Obj_InsideTheDekuTree_SpiderWeb_A_01 burned");
    CHECK(CoopSeen::Boulder("Obj_Boulder_A_01", 3.24, 1) == "seen: boulder Obj_Boulder_A_01 moved 3.2 m, from p1");
    CHECK(CoopSeen::Pot("Obj_Pot_A_01", "carried", 3) == "seen: pot Obj_Pot_A_01 carried by p3");
    CHECK(CoopSeen::Pot("Obj_Pot_A_01", "broken", 4) == "seen: pot Obj_Pot_A_01 broken by p4");
    CHECK(CoopSeen::Shot("hook", 2, 640, 8.24) == "seen: shot hook of p2 drawn 640 ms, reach 8.2 m");
    CHECK(CoopSeen::Shot("boomerang", 1, 0, 0) == "seen: shot boomerang of p1 drawn 0 ms, reach 0.0 m");
    CHECK(CoopSeen::OcarinaHand(2) == "seen: ocarina in hand of p2");
    CHECK(CoopSeen::OcarinaNote(5, 2) == "seen: ocarina note 5 of p2");
    CHECK(CoopSeen::Hidden(3, "other area") == "seen: p3 hidden (other area)");
    CHECK(CoopSeen::Shown(3) == "seen: p3 shown");
    CHECK(CoopSeen::Held(3) == "seen: p3 held (their cutscene)");
    CHECK(CoopSeen::Gear(2, true, "Armor_Goron", "none") == "seen: gear of p2 (adult): tunic Armor_Goron, boots none");
    CHECK(CoopSeen::Activity(2, "HorseRide") == "seen: p2 activity HorseRide");
    CHECK(CoopSeen::LocalPad(2, 1) == "seen: local p2 moved by pad 1");
}

TEST_CASE("seen: a bad distance prints 0.0, never nan") {
    CHECK(CoopSeen::Boulder("Obj_Boulder_A_01", std::numeric_limits<double>::quiet_NaN(), 1) == "seen: boulder Obj_Boulder_A_01 moved 0.0 m, from p1");
}

TEST_CASE("seen: #86 hide changes say one line each, a first show says nothing") {
    const std::string shown, away = "other area", ours = "our cutscene", theirs = "their cutscene";
    CHECK(CoopSeen::HideChange(nullptr, "", 2).empty());  // first seen here, drawn: nothing
    CHECK(CoopSeen::HideChange(nullptr, away, 2) == "seen: p2 hidden (other area)");
    CHECK(CoopSeen::HideChange(&away, away, 2).empty());   // the same state each frame: no line
    CHECK(CoopSeen::HideChange(&away, "", 2) == "seen: p2 shown");
    CHECK(CoopSeen::HideChange(&shown, ours, 2) == "seen: p2 hidden (our cutscene)");
    CHECK(CoopSeen::HideChange(&ours, theirs, 2) == "seen: p2 held (their cutscene)");
    CHECK(CoopSeen::HideChange(&theirs, "", 2) == "seen: p2 shown");
    const std::string crawl = "crawlspace";  // issue 86: the Planner's why for a crawler
    CHECK(CoopSeen::HideChange(&shown, crawl, 2) == "seen: p2 hidden (crawlspace)");
    CHECK(CoopSeen::HideChange(&crawl, "", 2) == "seen: p2 shown");
}
