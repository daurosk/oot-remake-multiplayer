// Tests for /teleport <player> (lichii/hook/coop_teleport.cpp).
#include <doctest/doctest.h>

#include <ostream>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_teleport.h"

namespace proto = coop::protocol;
using CoopTeleport::Command;
using CoopTeleport::Grounded;
using CoopTeleport::Local;
using CoopTeleport::Player;
using CoopTeleport::Trip;
using CoopTeleport::Vec;

namespace {

constexpr std::uint64_t kS = 1'000'000;

const std::vector<Player> kPlayers{{1, "Link"}, {2, "Saria"}, {3, "Sam"}, {4, ""}};

Local At(const char* scene, float x, float y, float z) {
    Local l;
    l.scene = scene;
    l.position = Vec{x, y, z};
    l.age = proto::Age::child;
    return l;
}

proto::JoinTarget Target(const char* scene, float x, float y, float z) {
    proto::JoinTarget t;
    t.scene = scene;
    t.position = {x, y, z};
    t.rotation = {0, 0, 0, 1};
    return t;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines) {
        if (l.find(part) != std::string::npos) return true;
    }
    return false;
}

} // namespace

TEST_CASE("teleport: the command is parsed, chat is not") {
    CHECK_FALSE(CoopTeleport::Parse("hello"));
    CHECK_FALSE(CoopTeleport::Parse("/teleportx saria"));
    CHECK_FALSE(CoopTeleport::Parse("/help"));
    const auto list = CoopTeleport::Parse("/teleport");
    REQUIRE(list);
    CHECK(list->kind == Command::Kind::list);
    const auto spaces = CoopTeleport::Parse("  /TELEPORT   ");
    REQUIRE(spaces);
    CHECK(spaces->kind == Command::Kind::list);
    const auto go = CoopTeleport::Parse("/Teleport  Saria the Kokiri ");
    REQUIRE(go);
    CHECK(go->kind == Command::Kind::go);
    CHECK(go->name == "Saria the Kokiri");
    const auto tp = CoopTeleport::Parse("/tp 2");
    REQUIRE(tp);
    CHECK(tp->name == "2");
}

TEST_CASE("teleport: the player is found by name, start of a name or number") {
    CHECK(CoopTeleport::FindPlayer("saria", kPlayers, 1).number == 2);
    CHECK(CoopTeleport::FindPlayer("SAM", kPlayers, 1).number == 3);  // whole name before a start
    CHECK(CoopTeleport::FindPlayer("sar", kPlayers, 1).number == 2);
    const auto both = CoopTeleport::FindPlayer("sa", kPlayers, 1);
    CHECK(both.number == 0);
    CHECK(both.error.find("Saria, Sam") != std::string::npos);
    CHECK(CoopTeleport::FindPlayer("4", kPlayers, 1).number == 4);
    CHECK(CoopTeleport::FindPlayer("p4", kPlayers, 1).name == "P4");
    CHECK(CoopTeleport::FindPlayer("link", kPlayers, 1).error == "teleport: that is you");
    CHECK(CoopTeleport::FindPlayer("1", kPlayers, 1).number == 0);
    const auto none = CoopTeleport::FindPlayer("mido", kPlayers, 1);
    CHECK(none.number == 0);
    CHECK(none.error.find("nobody called \"mido\"") != std::string::npos);
    // A start of our own name is not a match for us.
    const std::vector<Player> two{{1, "Sam"}, {2, "Saria"}};
    CHECK(CoopTeleport::FindPlayer("sa", two, 1).number == 2);
}

TEST_CASE("teleport: /teleport alone lists the others") {
    CHECK(CoopTeleport::ListLine(kPlayers, 1) == "teleport to: Saria (2), Sam (3), P4 (4). Type /teleport <name>");
    const std::vector<Player> alone{{1, "Link"}};
    CHECK(CoopTeleport::ListLine(alone, 1) == "teleport: nobody else is here");
}

TEST_CASE("teleport: the age of a scene comes from its name") {
    CHECK(CoopTeleport::AgeOfScene("KakarikoVillage_Child") == proto::Age::child);
    CHECK(CoopTeleport::AgeOfScene("KakarikoVillage_Adult") == proto::Age::adult);
    CHECK_FALSE(CoopTeleport::AgeOfScene("InsideTheDekuTree"));
    CHECK_FALSE(CoopTeleport::AgeOfScene("_Child"));
}

TEST_CASE("teleport: the grounded place is where Link last stood on its feet") {
    Grounded g;
    std::uint64_t t = 0;
    for (int i = 0; i < 5; ++i, t += kS / 10) {
        g.Add(At("Kokiri", 1.0f + i, 0.0f, 0.0f), t);  // walking on flat ground
    }
    REQUIRE(g.Last());
    CHECK(g.Last()->x == doctest::Approx(5.0f));
    CHECK(g.Scene() == "Kokiri");
    // A jump: the height changes fast; the place stays where Link stood.
    g.Add(At("Kokiri", 6.0f, 1.0f, 0.0f), t);
    t += kS / 10;
    g.Add(At("Kokiri", 7.0f, 1.5f, 0.0f), t);
    t += kS / 10;
    CHECK(g.Last()->x == doctest::Approx(5.0f));
    // Landed again: grounded only after kSteadyUs.
    g.Add(At("Kokiri", 8.0f, 0.5f, 0.0f), t);
    t += kS / 10;
    g.Add(At("Kokiri", 8.0f, 0.5f, 0.0f), t);
    CHECK(g.Last()->x == doctest::Approx(5.0f));
    t += kS / 2;
    g.Add(At("Kokiri", 8.0f, 0.5f, 0.0f), t);
    CHECK(g.Last()->x == doctest::Approx(8.0f));
    // An event: nothing new is taken.
    Local talk = At("Kokiri", 20.0f, 0.5f, 0.0f);
    talk.event = true;
    g.Add(talk, t + kS);
    g.Add(talk, t + 2 * kS);
    CHECK(g.Last()->x == doctest::Approx(8.0f));
}

TEST_CASE("teleport: the answer is refused when busy, in a boss fight or not grounded") {
    Grounded g;
    Local here = At("Kokiri", 3.0f, 0.0f, 4.0f);
    here.rotation = proto::Quat{0, 1, 0, 0};
    // Not stood still yet.
    auto a = CoopTeleport::AnswerFor(here, g);
    CHECK_FALSE(a.accept);
    CHECK(a.reason == proto::JoinRefuseReason::busy);
    g.Add(here, 0);
    g.Add(here, kS);
    a = CoopTeleport::AnswerFor(here, g);
    REQUIRE(a.accept);
    CHECK(a.target.scene == "Kokiri");
    CHECK(a.target.position == proto::Vec3{3.0f, 0.0f, 4.0f});
    CHECK(a.target.rotation == proto::Quat{0, 1, 0, 0});
    // Loading (no scene), an event, a fight.
    Local loading;
    CHECK(CoopTeleport::AnswerFor(loading, g).reason == proto::JoinRefuseReason::busy);
    Local talk = here;
    talk.event = true;
    CHECK(CoopTeleport::AnswerFor(talk, g).reason == proto::JoinRefuseReason::busy);
    Local fight = here;
    fight.fighting = true;
    CHECK(CoopTeleport::AnswerFor(fight, g).reason == proto::JoinRefuseReason::cannot_warp);
    // Another scene than where it stood: just loaded, not grounded there yet.
    CHECK_FALSE(CoopTeleport::AnswerFor(At("HyruleField_Child", 0, 0, 0), g).accept);
}

TEST_CASE("teleport: our own game refuses before anything is sent") {
    Trip trip;
    Local loading;
    auto a = trip.Start(2, "Saria", loading, 0);
    CHECK_FALSE(a.ask);
    CHECK(Has(a.lines, "wait until your game is loaded"));
    Local talk = At("Kokiri", 0, 0, 0);
    talk.event = true;
    a = trip.Start(2, "Saria", talk, 0);
    CHECK_FALSE(a.ask);
    CHECK(Has(a.lines, "not during a cutscene"));
    Local fight = At("InsideTheDekuTree", 0, 0, 0);
    fight.fighting = true;
    a = trip.Start(2, "Saria", fight, 0);
    CHECK_FALSE(a.ask);
    CHECK(Has(a.lines, "boss fight"));
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: the same scene moves Link at once") {
    Trip trip;
    const Local here = At("Kokiri", 0, 0, 0);
    auto a = trip.Start(2, "Saria", here, 0);
    REQUIRE(a.ask);
    CHECK(*a.ask == 2);
    CHECK(trip.phase() == Trip::Phase::asking);
    // An answer from another player is dropped.
    a = trip.Accepted(3, Target("Kokiri", 9, 9, 9), here, kS);
    CHECK_FALSE(a.move);
    a = trip.Accepted(2, Target("Kokiri", 5, 1, 6), here, kS);
    REQUIRE(a.move);
    CHECK(a.move->x == 5.0f);
    CHECK(a.move->z == 6.0f);
    CHECK_FALSE(a.scene);
    CHECK(Has(a.lines, "next to Saria"));
    CHECK(trip.phase() == Trip::Phase::idle);
    // A late second answer does nothing.
    CHECK_FALSE(trip.Accepted(2, Target("Kokiri", 5, 1, 6), here, kS).move);
}

TEST_CASE("teleport: another scene changes scene, then asks again and moves") {
    Trip trip;
    const Local here = At("Kokiri", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("KakarikoVillage_Child", 10, 2, 20), here, kS);
    REQUIRE(a.scene);
    CHECK(*a.scene == "KakarikoVillage_Child");
    CHECK(a.start == "Kakariko_WellSide");  // the entrance nearest Saria (-5.8 85.2 44.2)
    CHECK_FALSE(a.move);
    CHECK(Has(a.lines, "going to Saria in KakarikoVillage_Child"));
    CHECK(Has(a.lines, "talk to someone or read a sign"));  // the player's own event carries it (#197)
    CHECK(trip.phase() == Trip::Phase::travelling);
    // Asked again every 0.5 s until the game takes it.
    CHECK_FALSE(trip.Tick(here, kS + kS / 4).scene);
    const auto again = trip.Tick(here, kS + kS / 2);
    REQUIRE(again.scene);
    CHECK(again.start == "Kakariko_WellSide");  // every ask names the start point
    // The load: no scene (taken: the switch is dropped once), then the new
    // scene with its arrival event.
    Local loading;
    a = trip.Tick(loading, 2 * kS);
    CHECK_FALSE(a.scene);
    CHECK(a.release);
    CHECK_FALSE(a.cancel_scene);
    CHECK_FALSE(trip.Tick(loading, 2 * kS + kS / 2).release);
    Local arrived = At("KakarikoVillage_Child", 0, 0, 0);
    arrived.reserved_banc = "KakarikoVillage_Child";  // the game still holds it
    arrived.event = true;
    // #197: not emptied on arrival; the game's arrival step reads it.
    CHECK_FALSE(trip.Tick(arrived, 3 * kS).cancel_scene);
    CHECK(trip.phase() == Trip::Phase::settling);
    arrived.event = false;
    CHECK_FALSE(trip.Tick(arrived, 4 * kS).ask);  // the settle starts
    CHECK_FALSE(trip.Tick(arrived, 5 * kS).cancel_scene);
    a = trip.Tick(arrived, 4 * kS + Trip::kSettleUs);
    REQUIRE(a.ask);
    CHECK(a.cancel_scene);  // settled and the game left it: emptied now
    CHECK_FALSE(a.restore_start);
    CHECK(*a.ask == 2);
    CHECK(trip.phase() == Trip::Phase::asking_again);
    // Where Saria stands now.
    a = trip.Accepted(2, Target("KakarikoVillage_Child", 12, 2, 21), arrived, 6 * kS);
    REQUIRE(a.move);
    CHECK(a.move->x == 12.0f);
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: no event of our own, the request waits for the player's own talk or sign (#197)") {
    Trip trip;  // LICHII_COOP_TELEPORT_EVENT=0
    REQUIRE_FALSE(trip.map_event());
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("Graveyard_Child", -35, 98, 8), here, kS);
    REQUIRE(a.scene);
    CHECK_FALSE(a.start_event);
    bool says = false;
    for (const auto& line : a.lines) {
        says = says || line.find("talk to someone or read a sign") != std::string::npos;
    }
    CHECK(says);
    // The request is asked every 0.5 s, and no event is ever started.
    for (std::uint64_t t = kS + kS / 2; t < 20 * kS; t += kS / 2) {
        a = trip.Tick(here, t);
        CHECK_FALSE(a.start_event);
    }
    CHECK(trip.phase() == Trip::Phase::travelling);
    // The player talks: the game takes the request when the talk ends.
    Local talking = here;
    talking.event = true;
    CHECK_FALSE(trip.Tick(talking, 21 * kS).start_event);
    Local loading = here;
    loading.loading_banc = true;
    CHECK(trip.Tick(loading, 22 * kS).release);
}

TEST_CASE("teleport: the game's map change event carries another scene at once (teleport-direct-0116)") {
    Trip trip(true);
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("Graveyard_Child", -35, 98, 8), here, kS);
    REQUIRE(a.scene);
    CHECK(a.start_event);  // the map change event, asked at once
    CHECK_FALSE(a.start.empty());
    CHECK_FALSE(Has(a.lines, "talk to someone or read a sign"));
    CHECK(Has(a.lines, "going to Saria in Graveyard_Child"));
    // The event runs: nothing asked again meanwhile.
    Local busy = here;
    busy.event = true;
    for (std::uint64_t t = kS + kS / 2; t < 10 * kS; t += kS / 2) {
        CHECK_FALSE(trip.Tick(busy, t).start_event);
    }
    // The event reserved our scene (ReserveBancChange), then the load.
    Local reserved = here;
    reserved.reserved_banc = "Graveyard_Child";
    reserved.event = true;
    CHECK_FALSE(trip.Tick(reserved, 10 * kS).release);
    Local loading;
    loading.loading_banc = true;
    a = trip.Tick(loading, 11 * kS);
    CHECK(a.release);
    CHECK_FALSE(a.start_event);
    // Arrival: the game's arrival event, then it empties the request itself; settled: asked again, moved.
    Local arrived = At("Graveyard_Child", 0, 0, 0);
    arrived.reserved_banc = "Graveyard_Child";
    arrived.event = true;
    CHECK_FALSE(trip.Tick(arrived, 12 * kS).start_event);
    arrived.event = false;
    arrived.reserved_banc = "";
    CHECK(trip.Tick(arrived, 13 * kS).game_cleared);
    a = trip.Tick(arrived, 13 * kS + Trip::kSettleUs);
    REQUIRE(a.ask);
    CHECK_FALSE(a.cancel_scene);  // the game emptied it: nothing to write
    a = trip.Accepted(2, Target("Graveyard_Child", -30, 98, 8), arrived, 16 * kS);
    REQUIRE(a.move);
}

TEST_CASE("teleport: a map change event the game does not take is asked again, then given up") {
    Trip trip(true);
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35, 98, 8), here, kS).start_event);
    int asks = 1;
    Trip::Actions a;
    std::uint64_t t = kS;
    for (; t < 30 * kS && trip.phase() == Trip::Phase::travelling; t += kS / 2) {
        a = trip.Tick(here, t);
        if (a.start_event) {
            ++asks;
            REQUIRE(a.scene);  // with its arguments
            CHECK(*a.scene == "Graveyard_Child");
            CHECK_FALSE(a.start.empty());
        }
    }
    CHECK(asks == Trip::kMaxEventAsks);
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK(a.cancel_scene);
    CHECK(Has(a.lines, "did not start the map change"));
    CHECK(t < 15 * kS);  // well before the 60 s give-up
}

TEST_CASE("teleport: no map change event under a game menu, asked once it closes (teleport-load-0130)") {
    // Owner's game 2026-12-03: /teleport from the - menu's row; with the world running in menus the event ran under
    // the menu, reserved HyruleField_Child, and the load (Main.module's Event case) never ran while the menu was up.
    Trip trip(true);
    Local menu = At("KokiriForest_Child", 0, 0, 0);
    menu.menu = true;
    trip.Start(2, "B", menu, 0);
    auto a = trip.Accepted(2, Target("HyruleField_Child", 0, 0, 0), menu, kS);
    REQUIRE(a.scene);
    CHECK_FALSE(a.start_event);  // not under the menu
    CHECK(trip.phase() == Trip::Phase::travelling);
    // The menu stays up far past the give-up time: no event, never given up.
    for (std::uint64_t t = kS; t < kS + 2 * Trip::kGiveUpUs; t += kS / 2) {
        a = trip.Tick(menu, t);
        CHECK_FALSE(a.start_event);
        CHECK_FALSE(a.cancel_scene);
    }
    CHECK(trip.phase() == Trip::Phase::travelling);
    // Closed: the event at once.
    Local here = menu;
    here.menu = false;
    a = trip.Tick(here, kS + 2 * Trip::kGiveUpUs);
    CHECK(a.start_event);
    REQUIRE(a.scene);
    CHECK(*a.scene == "HyruleField_Child");
}

TEST_CASE("teleport: a game menu holds the give-up clock at most kMenuWaitUs, then the trip is given up (gamebreak-sweep-0130)") {
    // A menu reading stuck at true must not keep the trip (and Underway) for ever.
    Trip trip(true);
    Local menu = At("KokiriForest_Child", 0, 0, 0);
    menu.menu = true;
    trip.Start(2, "B", menu, 0);
    REQUIRE(trip.Accepted(2, Target("HyruleField_Child", 0, 0, 0), menu, kS).scene);
    Trip::Actions a;
    int said = 0;
    std::uint64_t t = kS;
    for (; t < kS + Trip::kMenuWaitUs; t += kS / 2) {
        a = trip.Tick(menu, t);
        CHECK_FALSE(a.cancel_scene);
        said += a.menu_wait_over ? 1 : 0;
    }
    CHECK(said == 0);
    CHECK(trip.phase() == Trip::Phase::travelling);
    for (; t < kS + Trip::kMenuWaitUs + 2 * Trip::kGiveUpUs && trip.phase() == Trip::Phase::travelling; t += kS / 2) {
        a = trip.Tick(menu, t);
        said += a.menu_wait_over ? 1 : 0;
    }
    CHECK(said == 1);
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK(a.cancel_scene);
    CHECK(Has(a.lines, "did not change scene in time"));
    CHECK(t > kS + Trip::kMenuWaitUs + Trip::kGiveUpUs);   // the normal give-up time after the cap, not at once
}

TEST_CASE("teleport: a load the game's own event asked is never given up nor emptied (teleport-load-0130)") {
    Trip trip(true);
    const Local here = At("KokiriForest_Child", 0, 0, 0);
    trip.Start(2, "B", here, 0);
    REQUIRE(trip.Accepted(2, Target("HyruleField_Child", 0, 0, 0), here, kS).start_event);
    // The event reserved our scene and asked its load (ChangeBancOnEvent); the load waits (a menu came up after it).
    Local waiting = here;
    waiting.reserved_banc = "HyruleField_Child";
    waiting.load_pending = true;
    waiting.event = true;
    Trip::Actions a;
    for (std::uint64_t t = 2 * kS; t < 3 * Trip::kGiveUpUs; t += kS / 2) {
        a = trip.Tick(waiting, t);
        CHECK_FALSE(a.cancel_scene);
        CHECK_FALSE(a.start_event);
    }
    CHECK(trip.phase() == Trip::Phase::travelling);
    // The load comes: taken, as any trip.
    Local loading;
    loading.loading_banc = true;
    CHECK(trip.Tick(loading, 3 * Trip::kGiveUpUs).release);
}

TEST_CASE("teleport: a reservation that no event of the game waits for is still given up (teleport-load-0130)") {
    Trip trip(true);
    const Local here = At("KokiriForest_Child", 0, 0, 0);
    trip.Start(2, "B", here, 0);
    REQUIRE(trip.Accepted(2, Target("HyruleField_Child", 0, 0, 0), here, kS).start_event);
    Local stale = here;
    stale.reserved_banc = "HyruleField_Child";  // load_pending false
    Trip::Actions a;
    std::uint64_t t = 2 * kS;
    for (; t < 3 * Trip::kGiveUpUs && trip.phase() == Trip::Phase::travelling; t += kS / 2) {
        a = trip.Tick(stale, t);
    }
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK(a.cancel_scene);
    CHECK(Has(a.lines, "did not change scene in time"));
}

TEST_CASE("teleport: no second map change event in the gap between the first one's end and its load (row 329)") {
    // Owner P1 log 2026-11-28: the first Dm_SY_BancChangeGo began late and ended 1.2 s later, past 3 s after the ask;
    // the second was asked in the very next frame, the game's load began 0.1 s into it, the arrival never came.
    Trip trip(true);
    const Local here = At("DeathMountainTrail_Child", 0, 0, 0);
    trip.Start(2, "Camila", here, 0);
    REQUIRE(trip.Accepted(2, Target("KakarikoVillage_Child", 0, 0, 0), here, kS).start_event);
    CHECK_FALSE(trip.Tick(here, kS + kS / 2).start_event);  // not begun yet
    Local busy = here;
    busy.event = true;
    for (std::uint64_t t = 2 * kS + kS / 2; t <= 4 * kS + kS / 5; t += kS / 10) {
        CHECK_FALSE(trip.Tick(busy, t).start_event);
    }
    // Ended at 4.2 s (3.2 s after the ask): the load comes a frame later. Nothing asked meanwhile.
    CHECK_FALSE(trip.Tick(here, 4 * kS + kS / 4).start_event);
    Local loading = here;
    loading.loading_banc = true;
    const auto a = trip.Tick(loading, 4 * kS + kS / 3);
    CHECK(a.release);
    CHECK_FALSE(a.start_event);
}

TEST_CASE("teleport: the game's reservation of our scene is waited for, a refused event is asked again later (row 329)") {
    Trip trip(true);
    const Local here = At("DeathMountainTrail_Child", 0, 0, 0);
    trip.Start(2, "Camila", here, 0);
    REQUIRE(trip.Accepted(2, Target("KakarikoVillage_Child", 0, 0, 0), here, kS).start_event);
    // The event ran and reserved our scene; the load is late: no second event while the reservation names it.
    Local reserved = here;
    reserved.reserved_banc = "KakarikoVillage_Child";
    for (std::uint64_t t = kS + kS / 2; t < 10 * kS; t += kS / 2) {
        CHECK_FALSE(trip.Tick(reserved, t).start_event);
    }
    CHECK(trip.phase() == Trip::Phase::travelling);
    // Another trip whose event ran and was refused (nothing reserved): asked again 3 s after it ENDED.
    Trip other(true);
    other.Start(2, "Camila", here, 0);
    REQUIRE(other.Accepted(2, Target("KakarikoVillage_Child", 0, 0, 0), here, kS).start_event);
    Local busy = here;
    busy.event = true;
    CHECK_FALSE(other.Tick(busy, 3 * kS).start_event);
    CHECK_FALSE(other.Tick(here, 3 * kS + kS / 2).start_event);
    CHECK_FALSE(other.Tick(here, 5 * kS + kS / 2).start_event);
    CHECK(other.Tick(here, 6 * kS).start_event);
}

TEST_CASE("teleport: a scene's default start is its first start point, a boss stage has its own") {
    CHECK(CoopTeleport::DefaultStart("GohmaStage") == "GohmaStage");
    CHECK(CoopTeleport::DefaultStart("InsideTheDekuTree") == "Entrance");
    CHECK(CoopTeleport::DefaultStart("MorphaStage") == "MorphaStage");
    CHECK_FALSE(CoopTeleport::DefaultStart("Market").has_value());   // no age: not a scene
    CHECK_FALSE(CoopTeleport::DefaultStart("").has_value());
}

TEST_CASE("teleport: the arrival event is the entrance's own, else the plain one") {
    CHECK(CoopTeleport::ArrivalEvent("KakarikoVillage_Child", "KakarikoVillage_Entrance") ==
          "Dm_SY_BancChangeArrive_KakarikoVillage_01");
    CHECK(CoopTeleport::ArrivalEvent("InsideTheDekuTree", "Entrance") == "Dm_SY_BancChangeArrive_InsideTheDekuTree_01");
    CHECK(CoopTeleport::ArrivalEvent("KakarikoVillage_Child", "Kakariko_WellSide") == "Dm_SY_BancChangeArrive");
    CHECK(CoopTeleport::ArrivalEvent("KokiriForest_Child", "LostWoodBridge_FrontOfHyruleField") ==
          "Dm_SY_BancChangeArrive");
    // Every start point of the table has an arrival (the plain one at least).
    CHECK(CoopTeleport::ArrivalEvent("", "") == "Dm_SY_BancChangeArrive");
}

TEST_CASE("teleport: the minimap's hidden flag is the one Longshot's teleport clears") {
    CHECK(coop::protocol::flag_hash("MapIconDeactivateByAreaActor") == 0x9a4dd779u);
}

TEST_CASE("teleport: after the scene change, a busy or silent player still gives the first place") {
    for (int silent = 0; silent < 2; ++silent) {
        Trip trip;
        const Local here = At("Kokiri", 0, 0, 0);
        trip.Start(2, "Saria", here, 0);
        trip.Accepted(2, Target("HyruleField_Child", 10, 2, 20), here, kS);
        const Local arrived = At("HyruleField_Child", 0, 0, 0);
        trip.Tick(arrived, 2 * kS);
        trip.Tick(arrived, 3 * kS);
        REQUIRE(trip.Tick(arrived, 3 * kS + Trip::kSettleUs).ask);
        const auto a = silent ? trip.TimedOut(2) : trip.Refused(2, proto::JoinRefuseReason::busy);
        REQUIRE(a.move);
        CHECK(a.move->x == 10.0f);
        CHECK(trip.phase() == Trip::Phase::idle);
    }
    // They went on to another scene meanwhile: where they were.
    Trip trip;
    const Local here = At("Kokiri", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    trip.Accepted(2, Target("HyruleField_Child", 10, 2, 20), here, kS);
    const Local arrived = At("HyruleField_Child", 0, 0, 0);
    trip.Tick(arrived, 2 * kS);
    trip.Tick(arrived, 3 * kS);
    trip.Tick(arrived, 3 * kS + Trip::kSettleUs);
    const auto a = trip.Accepted(2, Target("LonLonRanch", 1, 1, 1), arrived, 6 * kS);
    REQUIRE(a.move);
    CHECK(a.move->x == 10.0f);
    CHECK(Has(a.lines, "has gone on to LonLonRanch"));
}

TEST_CASE("teleport: a scene for the other age is refused") {
    Trip trip;
    Local child = At("Kokiri", 0, 0, 0);
    trip.Start(2, "Saria", child, 0);
    const auto a = trip.Accepted(2, Target("KakarikoVillage_Adult", 1, 1, 1), child, kS);
    CHECK_FALSE(a.scene);
    CHECK_FALSE(a.move);
    CHECK(Has(a.lines, "a place for adult Link; yours is child"));
    // A scene of both ages is fine, and a dungeon warns about items.
    trip.Start(2, "Saria", child, 0);
    const auto d = trip.Accepted(2, Target("InsideTheDekuTree", 1, 1, 1), child, kS);
    CHECK(d.scene);
    CHECK(Has(d.lines, "you may need its items"));
}

TEST_CASE("teleport: refusals and time-outs from the other game") {
    const Local here = At("Kokiri", 0, 0, 0);
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    CHECK(trip.Refused(3, proto::JoinRefuseReason::busy).lines.empty());  // not ours
    auto a = trip.Refused(2, proto::JoinRefuseReason::cannot_warp);
    CHECK(Has(a.lines, "Saria is in a boss fight"));
    CHECK_FALSE(a.move);
    trip.Start(2, "Saria", here, 0);
    CHECK(Has(trip.Refused(2, proto::JoinRefuseReason::not_there).lines, "not in the game"));
    trip.Start(2, "Saria", here, 0);
    CHECK(Has(trip.Refused(2, proto::JoinRefuseReason::busy).lines, "Saria is busy"));
    trip.Start(2, "Saria", here, 0);
    CHECK(Has(trip.Refused(2, static_cast<proto::JoinRefuseReason>(9)).lines, "reason 9"));
    trip.Start(2, "Saria", here, 0);
    CHECK(Has(trip.TimedOut(2).lines, "no answer from Saria"));
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: a scene change not taken is given up and cleared") {
    const Local here = At("Kokiri", 0, 0, 0);
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS);
    CHECK_FALSE(trip.Tick(here, kS + Trip::kGiveUpUs).cancel_scene);
    const auto a = trip.Tick(here, 2 * kS + Trip::kGiveUpUs);
    CHECK(a.cancel_scene);
    CHECK(Has(a.lines, "did not change scene in time"));
    CHECK(trip.phase() == Trip::Phase::idle);
    // The player leaving, or a new /teleport, also clears it.
    trip.Start(2, "Saria", here, 0);
    trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS);
    CHECK(trip.Left(3).lines.empty());
    const auto left = trip.Left(2);
    CHECK(left.cancel_scene);
    CHECK(Has(left.lines, "Saria left"));
    trip.Start(2, "Saria", here, 0);
    trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS);
    const auto again = trip.Start(3, "Sam", here, 2 * kS);
    CHECK(again.cancel_scene);
    CHECK(again.ask);
    CHECK(Has(trip.Left(0).lines, "connection was lost"));
}

TEST_CASE("teleport: leaving the scene while settling stops") {
    const Local here = At("Kokiri", 0, 0, 0);
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS);
    trip.Tick(At("HyruleField_Child", 0, 0, 0), 2 * kS);
    CHECK(trip.phase() == Trip::Phase::settling);
    const auto a = trip.Tick(At("LonLonRanch", 0, 0, 0), 3 * kS);
    CHECK(Has(a.lines, "you left Hyrule"));
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: another scene always names a start point of that scene") {
    // The black picture seen in a test run: Graveyard_Child loaded with Kakariko's start
    // name. The start is the entrance nearest the player there.
    CHECK(CoopTeleport::NearestStart("Graveyard_Child", Vec{-35.7f, 98.0f, 8.5f}) == "GraveYard_KakarikoSide");
    CHECK(CoopTeleport::NearestStart("Graveyard_Child", Vec{60.0f, 108.0f, 2.0f}) == "GraveYard_ShadowTempleSide");
    CHECK(CoopTeleport::NearestStart("KokiriForest_Child", Vec{80.0f, 115.0f, -20.0f}) == "FrontDekuTree");
    CHECK(CoopTeleport::NearestStart("InsideTheDekuTree", Vec{0, 0, 0}) == "Entrance");
    // Warp-song and cutscene starts are never picked: they may start an event.
    CHECK(CoopTeleport::NearestStart("Graveyard_Child", Vec{64.65f, 108.97f, 2.48f}) != "ShadowNocturne");
    CHECK(CoopTeleport::NearestStart("KokiriForest_Child", Vec{39.6f, 113.3f, 0.0f}) != "After_DekuWither");
    CHECK_FALSE(CoopTeleport::NearestStart("NoSuchScene", Vec{0, 0, 0}));
    CHECK_FALSE(CoopTeleport::NearestStart("", Vec{0, 0, 0}));

    Trip trip;
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS);
    REQUIRE(a.scene);
    CHECK(a.start == "GraveYard_KakarikoSide");
    // A scene with no start point known: refused, no scene change asked.
    trip.Start(2, "Saria", here, 0);
    a = trip.Accepted(2, Target("NoSuchScene_Child", 1, 1, 1), here, kS);
    CHECK_FALSE(a.scene);
    CHECK_FALSE(a.move);
    CHECK(Has(a.lines, "no start point known"));
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: a taken scene change is not asked again while it loads") {
    Trip trip;
    Local here = At("Kokiri", 0, 0, 0);
    here.reserved_banc = "";
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS).scene);
    // Our request is in the game's flag: not taken yet, asked again.
    here.reserved_banc = "HyruleField_Child";
    auto a = trip.Tick(here, kS + kS / 2);
    CHECK(a.scene);
    CHECK_FALSE(a.release);
    // The game started loading (Sequence_IsLoadingBanc), the old scene still
    // read: taken, the switch dropped, no new ask.
    here.loading_banc = true;
    a = trip.Tick(here, 2 * kS);
    CHECK(a.release);
    CHECK_FALSE(a.scene);
    CHECK_FALSE(trip.Tick(here, 9 * kS).scene);  // still loading: never asked again
    // Arrived while the load flag is still up: nothing is cleared yet (#197:
    // the game's arrival reads the request); the settle waits for the load.
    Local arrived = At("HyruleField_Child", 0, 0, 0);
    arrived.loading_banc = true;
    arrived.reserved_banc = "HyruleField_Child";
    a = trip.Tick(arrived, 10 * kS);
    CHECK_FALSE(a.cancel_scene);
    CHECK(trip.phase() == Trip::Phase::settling);
    CHECK_FALSE(trip.Tick(arrived, 10 * kS + 2 * Trip::kSettleUs).ask);
    arrived.loading_banc = false;
    CHECK_FALSE(trip.Tick(arrived, 13 * kS).ask);
    a = trip.Tick(arrived, 13 * kS + Trip::kSettleUs);
    CHECK(a.ask);
    CHECK(a.cancel_scene);  // settled, the game left it: emptied now
}

TEST_CASE("teleport: the game emptying the request counts as taken, a load elsewhere asks again") {
    Trip trip;
    Local here = At("Kokiri", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("HyruleField_Child", 1, 1, 1), here, kS).scene);
    here.reserved_banc = "HyruleField_Child";  // our request, as the game shows it
    CHECK_FALSE(trip.Tick(here, kS + kS / 20).release);
    here.reserved_banc = "";  // ChangeBancOnMain took it and emptied it
    auto a = trip.Tick(here, kS + kS / 10);
    CHECK(a.release);
    CHECK_FALSE(trip.Tick(here, kS + kS / 2).scene);
    CHECK_FALSE(trip.Tick(here, kS + Trip::kRearmUs - 1).scene);
    // Still not there after kRearmUs with no load running: asked again.
    a = trip.Tick(here, kS + kS / 10 + Trip::kRearmUs);
    CHECK(a.scene);
    CHECK(*a.scene == "HyruleField_Child");
    CHECK(trip.phase() == Trip::Phase::travelling);
}

TEST_CASE("teleport: a trip that never arrives puts the old start name back, an arrival keeps it") {
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    Trip trip;
    // Given up.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    auto a = trip.Tick(here, 2 * kS + Trip::kGiveUpUs);
    CHECK(a.cancel_scene);
    CHECK(a.restore_start);
    // The player left.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    a = trip.Left(2);
    CHECK(a.cancel_scene);
    CHECK(a.restore_start);
    // A new /teleport while travelling.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    a = trip.Start(3, "Sam", here, 2 * kS);
    CHECK(a.cancel_scene);
    CHECK(a.restore_start);
    // Arrived and settled: the request is cleared, the start name (that
    // scene's own) kept.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    CHECK_FALSE(trip.Tick(At("Graveyard_Child", 0, 0, 0), 2 * kS).cancel_scene);
    CHECK_FALSE(trip.Tick(At("Graveyard_Child", 0, 0, 0), 3 * kS).cancel_scene);
    a = trip.Tick(At("Graveyard_Child", 0, 0, 0), 3 * kS + Trip::kSettleUs);
    CHECK(a.ask);
    CHECK(a.cancel_scene);
    CHECK_FALSE(a.restore_start);
    // Not travelling: leaving clears nothing.
    trip.Start(2, "Saria", here, 0);
    a = trip.Left(2);
    CHECK_FALSE(a.cancel_scene);
    CHECK_FALSE(a.restore_start);
}

TEST_CASE("teleport: scenes with only special starts have no start point") {
    // Boss rush and ending starts may start an event: those scenes are refused.
    CHECK_FALSE(CoopTeleport::NearestStart("BossRushIntervalRoom", Vec{0, 0, 4}));
    CHECK_FALSE(CoopTeleport::NearestStart("Demo_ShootingLocation_Tapestry_ED", Vec{0, 0, 0}));
    CHECK_FALSE(CoopTeleport::NearestStart("SageRoom", Vec{0, 0, 0}));
    // Lake Hylia is part of Hyrule Field: an entrance of that scene is named.
    CHECK(CoopTeleport::NearestStart("HyruleField_Child", Vec{-300.0f, 100.0f, 300.0f}));
}

TEST_CASE("teleport: the frame that asks does not count the old empty request as taken") {
    // Frame reads the game's flags, then Accepted asks and Tick runs, all in
    // one frame: the flag still holds what was there before our ask ("").
    Trip trip;
    Local here = At("KakarikoVillage_Child", 0, 0, 0);
    here.reserved_banc = "";
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS);
    REQUIRE(a.scene);
    a = trip.Tick(here, kS);
    CHECK_FALSE(a.release);
    CHECK_FALSE(a.cancel_scene);
    // Next frames, still "" (the write not seen yet): not taken, asked again.
    CHECK_FALSE(trip.Tick(here, kS + kS / 4).release);
    CHECK(trip.Tick(here, kS + kS / 2).scene);
    // The game shows our request, then empties it: taken.
    here.reserved_banc = "Graveyard_Child";
    CHECK_FALSE(trip.Tick(here, kS + kS * 6 / 10).release);
    here.reserved_banc = "";
    CHECK(trip.Tick(here, kS + kS * 7 / 10).release);
}

TEST_CASE("teleport: no give-up in the middle of a load, and no old start put back after a load") {
    Trip trip;
    Local here = At("KakarikoVillage_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    // Taken: a load runs past the give-up time.
    here.loading_banc = true;
    CHECK(trip.Tick(here, 2 * kS).release);
    auto a = trip.Tick(here, 2 * kS + Trip::kGiveUpUs);
    CHECK_FALSE(a.cancel_scene);
    CHECK(trip.phase() == Trip::Phase::travelling);
    // It ended in a third scene; given up there: the start name (that
    // scene's own) is kept, not the one from before the trip.
    Local elsewhere = At("HyruleField_Child", 0, 0, 0);
    a = trip.Tick(elsewhere, 3 * kS + Trip::kGiveUpUs);
    CHECK(a.cancel_scene);
    CHECK_FALSE(a.restore_start);
    // Same for a player leaving or a new /teleport after a load.
    trip.Start(2, "Saria", here, 0);
    here.loading_banc = false;
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    here.loading_banc = true;
    CHECK(trip.Tick(here, 2 * kS).release);
    a = trip.Left(2);
    CHECK(a.cancel_scene);
    CHECK_FALSE(a.restore_start);
}

TEST_CASE("teleport: the spectate camera's room rule (CheckMove) stays in our room of a dungeon") {
    using CoopTeleport::CheckMove;
    using CoopTeleport::MoveCheck;
    // Two rooms of the Deku Tree, placements far apart; one Kokiri Forest point.
    const CoopRooms::Table rooms({{"InsideTheDekuTree", 0, 0.0f, 0.0f, 0.0f},
                                  {"InsideTheDekuTree", 0, 5.0f, 0.0f, 5.0f},
                                  {"InsideTheDekuTree", 2, -33.0f, 110.0f, 10.0f}});
    const Vec entrance{1.0f, 0.0f, 1.0f};
    const Vec slingshot_room{-33.2f, 109.8f, 10.4f};
    CHECK(CheckMove(rooms, "InsideTheDekuTree", entrance, slingshot_room) == MoveCheck::other_room);
    CHECK(CheckMove(rooms, "InsideTheDekuTree", entrance, Vec{4.0f, 0.0f, 4.0f}) == MoveCheck::ok);
    // No room known for a spot (no table, or too far from every placement): only short distances.
    const CoopRooms::Table none;
    CHECK(CheckMove(none, "InsideTheDekuTree", entrance, slingshot_room) == MoveCheck::too_far);
    CHECK(CheckMove(none, "InsideTheDekuTree", entrance, Vec{6.0f, 0.0f, 6.0f}) == MoveCheck::ok);
    // Outside dungeons anything.
    CHECK(CheckMove(none, "KakarikoVillage_Child", entrance, slingshot_room) == MoveCheck::ok);
}

TEST_CASE("teleport: after a load into a dungeon we are moved next to them in any room (issue 197)") {
    // teleport-197: Kokiri Forest -> B in the Deku Tree's slingshot room (2F). The map change lands
    // us at the Entrance start; once settled the trip asks again and moves us to B's spot, in another
    // room of the dungeon (moving Link loads his room; no "another room" refusal any more).
    Trip trip(true);
    const Local here = At("KokiriForest_Child", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    auto a = trip.Accepted(2, Target("InsideTheDekuTree", -33.2f, 109.8f, 10.4f), here, kS);
    REQUIRE(a.scene);
    CHECK(a.start == "Entrance");
    Local loading;
    loading.loading_banc = true;
    trip.Tick(loading, 2 * kS);
    Local arrived = At("InsideTheDekuTree", 0.2f, 101.0f, 14.7f);
    arrived.reserved_banc = "";
    a = trip.Tick(arrived, 3 * kS);
    for (std::uint64_t t = 3 * kS; !a.ask && t < 10 * kS; t += kS / 4) {
        a = trip.Tick(arrived, t);
    }
    REQUIRE(a.ask);
    a = trip.Accepted(2, Target("InsideTheDekuTree", -33.2f, 109.8f, 10.4f), arrived, 5 * kS);
    REQUIRE(a.move);
    CHECK(a.move->x == doctest::Approx(-33.2f));
    CHECK(a.move->z == doctest::Approx(10.4f));
    REQUIRE(a.lines.size() == 1);
    CHECK(a.lines[0] == "teleport: next to Saria");
    CHECK(trip.phase() == Trip::Phase::idle);
}

TEST_CASE("teleport: the request stays for the game's arrival, which empties it itself (issue 197)") {
    const Local here = At("KokiriForest_Child", 0, 0, 0);
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("InsideTheDekuTree", -33.2f, 109.8f, 10.4f), here, kS).scene);
    Local loading;
    loading.loading_banc = true;
    CHECK(trip.Tick(loading, 2 * kS).release);
    // The first frame of the new scene: the request is still the game's to read.
    Local arrived = At("InsideTheDekuTree", 0.2f, 101.0f, 14.7f);
    arrived.reserved_banc = "InsideTheDekuTree";
    auto a = trip.Tick(arrived, 3 * kS);
    CHECK_FALSE(a.cancel_scene);
    CHECK(trip.phase() == Trip::Phase::settling);
    // The arrival event runs, then the game empties the request (banc "").
    arrived.event = true;
    a = trip.Tick(arrived, 3 * kS + kS / 2);
    CHECK_FALSE(a.cancel_scene);
    CHECK_FALSE(a.game_cleared);
    arrived.event = false;
    arrived.reserved_banc = "";
    a = trip.Tick(arrived, 4 * kS);
    CHECK_FALSE(a.cancel_scene);
    CHECK(a.game_cleared);  // logged once ("scene change cleared by the game")
    // Settled: asks again, and writes nothing (the game emptied it).
    a = trip.Tick(arrived, 4 * kS + Trip::kSettleUs);
    CHECK(a.ask);
    CHECK_FALSE(a.cancel_scene);
    CHECK_FALSE(a.game_cleared);
    // Nothing left to clear afterwards either.
    CHECK_FALSE(trip.Left(2).cancel_scene);
}

TEST_CASE("teleport: a request still there is emptied when leaving or a new /teleport while settling (issue 197)") {
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    Local arrived = At("Graveyard_Child", 0, 0, 0);
    arrived.reserved_banc = "Graveyard_Child";
    // Left the scene while settling.
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    CHECK_FALSE(trip.Tick(arrived, 2 * kS).cancel_scene);
    auto a = trip.Tick(At("KakarikoVillage_Child", 0, 0, 0), 3 * kS);
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK(a.cancel_scene);
    // The other player left while settling.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    CHECK_FALSE(trip.Tick(arrived, 2 * kS).cancel_scene);
    CHECK(trip.Left(2).cancel_scene);
    // A new /teleport while settling.
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    CHECK_FALSE(trip.Tick(arrived, 2 * kS).cancel_scene);
    CHECK(trip.Start(3, "Sam", arrived, 3 * kS).cancel_scene);
}

TEST_CASE("teleport: a settle given up during a load empties the request after the load (issue 197)") {
    const Local here = At("KakarikoVillage_Child", 0, 0, 0);
    Trip trip;
    trip.Start(2, "Saria", here, 0);
    REQUIRE(trip.Accepted(2, Target("Graveyard_Child", -35.7f, 98.0f, 8.5f), here, kS).scene);
    Local arrived = At("Graveyard_Child", 0, 0, 0);
    arrived.reserved_banc = "Graveyard_Child";
    CHECK_FALSE(trip.Tick(arrived, 2 * kS).cancel_scene);
    // The arrival keeps taking our request: a load again, past the settle's give-up.
    Local loading = arrived;
    loading.loading_banc = true;
    auto a = trip.Tick(loading, 2 * kS + 2 * Trip::kGiveUpUs);
    CHECK(Has(a.lines, "did not settle"));
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK_FALSE(a.cancel_scene);  // never during a load
    CHECK_FALSE(trip.Tick(loading, 3 * kS + 2 * Trip::kGiveUpUs).cancel_scene);
    // Loading, the scene unreadable: still nothing.
    Local gone;
    CHECK_FALSE(trip.Tick(gone, 4 * kS + 2 * Trip::kGiveUpUs).cancel_scene);
    // The first tick outside the load empties it, once.
    a = trip.Tick(arrived, 5 * kS + 2 * Trip::kGiveUpUs);
    CHECK(a.cancel_scene);
    CHECK_FALSE(a.restore_start);
    CHECK_FALSE(trip.Tick(arrived, 6 * kS + 2 * Trip::kGiveUpUs).cancel_scene);
    CHECK_FALSE(trip.Left(2).cancel_scene);
}

TEST_CASE("teleport: no teleport to a Link of the other age in a place of both ages") {
    Trip trip;
    const Local here = At("SpiritTemple", 0, 0, 0);  // our Link is a child (At)
    REQUIRE(trip.Start(2, "Nabooru", here, 0).ask);
    auto a = trip.Accepted(2, Target("SpiritTemple", 5, 1, 6), here, kS, proto::Age::adult);
    CHECK_FALSE(a.move);
    CHECK_FALSE(a.scene);
    CHECK(Has(a.lines, "another age's Link"));
    // The same age: allowed as before.
    Trip same;
    REQUIRE(same.Start(2, "Nabooru", here, 0).ask);
    CHECK(same.Accepted(2, Target("SpiritTemple", 5, 1, 6), here, kS, proto::Age::child).move);
}

TEST_CASE("teleport: IsKnownScene is exact and ScenesLike completes a name given without its age") {
    CHECK(CoopTeleport::IsKnownScene("Market_Child"));
    CHECK(CoopTeleport::IsKnownScene("Market_Adult"));
    CHECK(CoopTeleport::IsKnownScene("InsideTheDekuTree"));
    CHECK(CoopTeleport::IsKnownScene("BossRushIntervalRoom"));
    CHECK_FALSE(CoopTeleport::IsKnownScene("Market"));
    CHECK_FALSE(CoopTeleport::IsKnownScene("market_child"));
    CHECK_FALSE(CoopTeleport::IsKnownScene(""));
    const auto like = CoopTeleport::ScenesLike("Market");
    REQUIRE(like.size() == 2);
    CHECK(like[0] == "Market_Adult");
    CHECK(like[1] == "Market_Child");
    CHECK(CoopTeleport::ScenesLike("Nothing").empty());
    CHECK(CoopTeleport::ScenesLike("").empty());
    CHECK(CoopTeleport::ScenesLike("Zora", 3).size() == 3);  // capped
}

// Issue 289: the stages the game enters with the starter '' (DreamBossStage's EventReserveBancChange) and EnemyMuseum.
constexpr const char* kNoStarterStages[] = {
    "GohmaStage", "DodongoStage", "BarinadeStage", "PhantomGanonStage", "VolvagiaStage", "MorphaStage",
    "BongoBongoStage", "TwinrovaStage", "GanondorfStage", "GanonStage", "BigOctoStage", "DarkLinkStage",
    "DeadHandStage", "DinolfosStage", "FlareDancerStage", "GerudoThiefStage", "IronKnuckleBlackStage",
    "IronKnuckleWhiteStage", "LizalfosStage", "MegStage", "NaboruStage", "StalfosStage", "StalfosWeakStage",
    "WolfosStage", "WolfosWhiteStage", "EnemyMuseum"};

// Issue 289: a start with no entrance actor of its name (a boss stage) has no starter for its arrival event.
TEST_CASE("teleport: the arrival's starter: only a start with an entrance actor has one") {
    using CoopTeleport::ArrivalHasStarter;
    for (const char* stage : kNoStarterStages) {
        CAPTURE(stage);
        const auto start = CoopTeleport::DefaultStart(stage);
        REQUIRE(start);
        CHECK_FALSE(ArrivalHasStarter(stage, *start));
    }
    // Entrances the game's own loading zones use.
    CHECK(ArrivalHasStarter("DodongoCavern", "DodongoCavern_MountainTrailSide"));
    CHECK(ArrivalHasStarter("InsideTheDekuTree", "Entrance"));
    CHECK(ArrivalHasStarter("KakarikoVillage_Child", "KakarikoVillage_Entrance"));
    // A start the list lacks: the game's reservation is left alone.
    CHECK(ArrivalHasStarter("VolvagiaStage", "NoSuchStart"));
    CHECK(ArrivalHasStarter("NoSuchScene", "NoSuchStart"));
}

TEST_CASE("teleport: the arrival's starter is emptied for a boss stage, after the game reserved it") {
    using CoopTeleport::ArrivalStarter;
    const std::optional<std::string> none;
    const std::optional<std::string> stage = std::string("VolvagiaStage");
    const std::optional<std::string> empty = std::string();
    ArrivalStarter s;
    CHECK_FALSE(s.active());
    CHECK_FALSE(s.Tick(stage, stage, false, 0));  // nothing asked: never a write

    s.Begin("VolvagiaStage", "VolvagiaStage", 1 * kS);
    REQUIRE(s.active());
    // Before the game's event reserved our scene nothing is written, whatever the starter holds.
    CHECK_FALSE(s.Tick(empty, stage, false, 1 * kS + 1));
    CHECK_FALSE(s.Tick(none, none, false, 1 * kS + 2));
    // The event reserved the scene and named the start as the starter: emptied.
    CHECK(s.Tick(stage, stage, false, 2 * kS));
    CHECK(s.writes() == 1);
    CHECK_FALSE(s.Tick(stage, empty, false, 2 * kS + 1));  // it is empty: nothing to write
    // Written again by the game (its queue): emptied again, also during the load.
    CHECK(s.Tick(stage, stage, true, 3 * kS));
    CHECK(s.writes() == 2);
    CHECK_FALSE(s.Tick(none, none, true, 4 * kS));  // flags not read: nothing
    CHECK(s.active());
    // The load is over and the game cleared its reservation: over.
    CHECK_FALSE(s.Tick(empty, empty, false, 8 * kS));
    CHECK_FALSE(s.active());
    CHECK_FALSE(s.Tick(stage, stage, false, 9 * kS));
}

// Row 289 itself: a bleed-out in a stage respawns 'to the entrance' = NearestStart in our own scene, asked by the same
// map change event; wherever our Link lay, that start is one whose arrival starter is emptied (else black for good).
TEST_CASE("teleport: the respawn's entrance in a boss stage gets its arrival starter emptied, wherever we lay") {
    using CoopTeleport::ArrivalStarter;
    using CoopTeleport::Vec;
    for (const char* stage : kNoStarterStages) {
        for (const Vec at : {Vec{0, 0, 0}, Vec{-64.5f, 102.4f, 0}, Vec{500, -200, 500}, Vec{-500, 300, -500}}) {
            CAPTURE(stage);
            CAPTURE(at.x);
            const auto start = CoopTeleport::NearestStart(stage, at);
            REQUIRE(start);
            ArrivalStarter s;
            s.Begin(stage, *start, 0);
            CHECK(s.active());
            // Same scene reloaded: the game's reservation names the scene we are in; its starter is emptied.
            const std::optional<std::string> banc = std::string(stage);
            CHECK(s.Tick(banc, *start, false, 1));
        }
    }
}

TEST_CASE("teleport: the arrival's starter: an entrance with its actor is never touched, an event never taken ends") {
    using CoopTeleport::ArrivalStarter;
    const std::optional<std::string> cavern = std::string("DodongoCavern");
    const std::optional<std::string> side = std::string("DodongoCavern_MountainTrailSide");
    ArrivalStarter s;
    s.Begin("DodongoCavern", "DodongoCavern_MountainTrailSide", 0);
    CHECK_FALSE(s.active());
    CHECK_FALSE(s.Tick(cavern, side, false, 1));

    // A stage, but the game never reserved it (the event was refused): given up, nothing written.
    const std::optional<std::string> other = std::string("FireTemple");
    const std::optional<std::string> stage = std::string("VolvagiaStage");
    s.Begin("VolvagiaStage", "VolvagiaStage", 0);
    CHECK_FALSE(s.Tick(other, stage, false, ArrivalStarter::kUnseenUs - 1));
    CHECK(s.active());
    CHECK_FALSE(s.Tick(other, stage, false, ArrivalStarter::kUnseenUs));
    CHECK_FALSE(s.active());
    CHECK(s.writes() == 0);

    // Reserved but never cleared by the game: ends after a time no load takes.
    s.Begin("VolvagiaStage", "VolvagiaStage", 0);
    CHECK(s.Tick(stage, stage, false, 1 * kS));
    CHECK_FALSE(s.Tick(stage, std::string(), false, 1 * kS + ArrivalStarter::kSeenUs));
    CHECK_FALSE(s.active());

    // A new ask starts afresh.
    s.Begin("GohmaStage", "GohmaStage", 500 * kS);
    CHECK(s.active());
    CHECK(s.writes() == 0);
    CHECK(s.scene() == "GohmaStage");
}

// respawn-289: the respawn 'to the entrance' is our own scene again, so it is a place move to the start point (no load,
// no arrival event that can stay black). Every boss stage, wherever we lay, has the place.
TEST_CASE("teleport: the respawn's entrance is a place move to the start point in our own scene") {
    using CoopTeleport::PlanEntranceRespawn;
    const auto volvagia = PlanEntranceRespawn(At("VolvagiaStage", 0, 0, 0));
    REQUIRE(volvagia);
    CHECK(volvagia->scene == "VolvagiaStage");
    CHECK(volvagia->start == "VolvagiaStage");
    REQUIRE(volvagia->place);
    // coop_start_points.inc: {"VolvagiaStage", "VolvagiaStage", -64.51f, 102.58f, -0.01f, false}
    CHECK(volvagia->place->x == doctest::Approx(-64.51f));
    CHECK(volvagia->place->y == doctest::Approx(102.58f));
    CHECK(volvagia->place->z == doctest::Approx(-0.01f));
    for (const char* stage : kNoStarterStages) {
        for (const Vec at : {Vec{0, 0, 0}, Vec{500, -200, 500}, Vec{-500, 300, -500}}) {
            CAPTURE(stage);
            const auto plan = PlanEntranceRespawn(At(stage, at.x, at.y, at.z));
            REQUIRE(plan);
            CHECK(plan->scene == stage);
            CHECK(plan->start == *CoopTeleport::NearestStart(stage, at));
            CHECK(plan->place.has_value());
        }
    }
    // A dungeon with several entrances: the nearest one, with its own place.
    const auto cavern = PlanEntranceRespawn(At("DodongoCavern", 0, 0, 0));
    REQUIRE(cavern);
    CHECK(cavern->start == *CoopTeleport::NearestStart("DodongoCavern", Vec{0, 0, 0}));
    CHECK(cavern->place.has_value());
    // Nothing known: no plan (the respawn's own fallback: up where we lay).
    CHECK_FALSE(PlanEntranceRespawn(At("NoSuchScene", 0, 0, 0)));
    Local nowhere;
    CHECK_FALSE(PlanEntranceRespawn(nowhere));
    Local no_place = At("VolvagiaStage", 0, 0, 0);
    no_place.position.reset();
    CHECK_FALSE(PlanEntranceRespawn(no_place));
}

namespace {
using CoopTeleport::ArrivalWatch;
using Act = ArrivalWatch::Act;
const std::optional<std::string> kNoFlag;
const std::optional<std::string> kField = std::string("HyruleField");
const std::optional<std::string> kKakariko = std::string("KakarikoVillage_Child");

// Our Go event to Kakariko asked at `t`; the game reserves it 0.5 s later, loads for 3 s: returns the load's end.
std::uint64_t ReserveAndLoad(ArrivalWatch& w, std::uint64_t t, bool retry = false) {
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", t, retry);
    REQUIRE(w.active());
    CHECK(w.Tick(kField, false, true, t + kS / 10) == Act::none);   // our Go event runs: not the arrival
    CHECK(w.Tick(kKakariko, false, true, t + kS / 2) == Act::none); // reserved
    CHECK(w.Tick(kKakariko, true, false, t + kS) == Act::none);     // loading
    CHECK(w.Tick(kNoFlag, true, false, t + 3 * kS) == Act::none);   // loading, flags not read
    CHECK(w.Tick(kKakariko, true, false, t + 4 * kS) == Act::none); // its last loading frame: the wait counts from it
    return t + 4 * kS;
}
}  // namespace

// Rows 289 + 329b: the black after a map change (no arrival event after the load, the fade kept) lasted for good;
// nothing watched it. Now it is asked again with no starter, at most kMaxRetries, then given up with a line.
TEST_CASE("teleport: arrival watch: a load with no arrival event after it is retried, then given up") {
    ArrivalWatch w;
    CHECK(w.Tick(kKakariko, false, false, 0) == Act::none);  // nothing asked
    std::uint64_t end = ReserveAndLoad(w, 1 * kS);
    // The scene runs, our Link in it, but no event begins (row 289's black): nothing until kStuckUs.
    CHECK(w.Tick(kKakariko, false, false, end) == Act::none);
    CHECK(w.Tick(kKakariko, false, false, end + ArrivalWatch::kStuckUs - 1) == Act::none);
    CHECK(w.Tick(kKakariko, false, false, end + ArrivalWatch::kStuckUs) == Act::retry);
    CHECK(w.retries() == 1);
    CHECK(w.active());  // waits for the glue's ask
    CHECK(w.retry_pending());
    CHECK(w.scene() == "KakarikoVillage_Child");
    CHECK(w.start() == "Kakariko_MountainTrailSide");
    // Retried and black again: the second retry, then given up.
    end = ReserveAndLoad(w, 20 * kS, true);
    CHECK(w.retries() == 1);
    CHECK(w.Tick(kKakariko, false, false, end + ArrivalWatch::kStuckUs) == Act::retry);
    CHECK(w.retries() == ArrivalWatch::kMaxRetries);
    end = ReserveAndLoad(w, 40 * kS, true);
    CHECK(w.Tick(kKakariko, false, false, end + ArrivalWatch::kStuckUs) == Act::gave_up);
    CHECK_FALSE(w.active());
    CHECK(w.Tick(kKakariko, false, false, end + 2 * ArrivalWatch::kStuckUs) == Act::none);
}

TEST_CASE("teleport: arrival watch: an arrival event after the load is the arrival, also after a retry") {
    ArrivalWatch w;
    std::uint64_t end = ReserveAndLoad(w, 0);
    CHECK(w.Tick(kKakariko, false, false, end) == Act::none);
    CHECK(w.Tick(kKakariko, false, true, end + kS) == Act::arrived);  // the arrival event began
    CHECK_FALSE(w.active());
    CHECK(w.retries() == 0);
    // A retry that arrives: over, its count shown for the log.
    end = ReserveAndLoad(w, 100 * kS);
    CHECK(w.Tick(kKakariko, false, false, end + ArrivalWatch::kStuckUs) == Act::retry);
    end = ReserveAndLoad(w, 120 * kS, true);
    CHECK(w.Tick(kKakariko, false, true, end + kS / 2) == Act::arrived);
    CHECK(w.retries() == 1);
    // A new map change of ours (not a retry) counts afresh.
    end = ReserveAndLoad(w, 200 * kS);
    CHECK(w.retries() == 0);
}

TEST_CASE("teleport: arrival watch: a slow load is never retried, a change the game never took ends quietly") {
    ArrivalWatch w;
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", 0);
    CHECK(w.Tick(kKakariko, false, true, kS) == Act::none);
    // A minute and more of loading (row 366's slow PC): no retry in the middle of it.
    for (std::uint64_t t = 2 * kS; t <= 120 * kS; t += 2 * kS) {
        CHECK(w.Tick(kKakariko, true, false, t) == Act::none);
    }
    CHECK(w.Tick(kKakariko, false, false, 121 * kS) == Act::none);
    CHECK(w.Tick(kKakariko, false, true, 122 * kS) == Act::arrived);
    // A load that never ends: given up after kLoadCapUs.
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", 0);
    CHECK(w.Tick(kKakariko, true, false, kS) == Act::none);
    CHECK(w.Tick(kKakariko, true, false, kS + ArrivalWatch::kLoadCapUs) == Act::gave_up);
    // The game never reserved our scene (the event refused: Link in the air): untaken, never a retry.
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", 0);
    CHECK(w.Tick(kField, false, false, ArrivalWatch::kUnseenUs - 1) == Act::none);
    CHECK(w.Tick(kField, false, false, ArrivalWatch::kUnseenUs) == Act::untaken);
    CHECK_FALSE(w.active());
    // Nothing to watch without a scene or start.
    w.Begin("", "Kakariko_MountainTrailSide", 0);
    CHECK_FALSE(w.active());
}

// review-b213-2: a retry that is never asked (row 329b: a scene with no Link, so no actor to bind the event to; or
// no free frame) ended in silence: the watch was already off. Now it waits for the ask and gives up with its line.
TEST_CASE("teleport: arrival watch: a retry never asked is given up, never silence") {
    ArrivalWatch w;
    const std::uint64_t end = ReserveAndLoad(w, 0);
    const std::uint64_t retry_at = end + ArrivalWatch::kStuckUs;
    REQUIRE(w.Tick(kNoFlag, false, false, retry_at) == Act::retry);
    // No Link: nothing is asked, whatever the flags say, until kRetryWaitUs.
    CHECK(w.Tick(kKakariko, false, false, retry_at + 1) == Act::none);
    CHECK(w.Tick(kNoFlag, true, false, retry_at + kS) == Act::none);
    CHECK(w.Tick(kNoFlag, false, true, retry_at + 2 * kS) == Act::none);  // not an arrival: our ask never went
    CHECK(w.Tick(kNoFlag, false, false, retry_at + ArrivalWatch::kRetryWaitUs - 1) == Act::none);
    CHECK(w.retry_pending());
    CHECK(w.Tick(kNoFlag, false, false, retry_at + ArrivalWatch::kRetryWaitUs) == Act::gave_up);
    CHECK_FALSE(w.active());
    CHECK_FALSE(w.retry_pending());
    CHECK(w.retries() == 1);
    // Asked in time (Link came back): watched again as an arrival.
    const std::uint64_t end2 = ReserveAndLoad(w, 100 * kS);
    REQUIRE(w.Tick(kNoFlag, false, false, end2 + ArrivalWatch::kStuckUs) == Act::retry);
    const std::uint64_t end3 = ReserveAndLoad(w, end2 + ArrivalWatch::kStuckUs + 5 * kS, true);
    CHECK_FALSE(w.retry_pending());
    CHECK(w.Tick(kKakariko, false, true, end3 + kS) == Act::arrived);
}

// The watch's retry empties the starter whatever the start (a start with its entrance actor too).
TEST_CASE("teleport: arrival watch's retry: the arrival starter is emptied for any start") {
    using CoopTeleport::ArrivalStarter;
    const std::optional<std::string> side = std::string("Kakariko_MountainTrailSide");
    ArrivalStarter s;
    s.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", 0);
    CHECK_FALSE(s.active());  // the first ask: the game's own starter is kept
    s.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", 0, true);
    REQUIRE(s.active());
    CHECK(s.Tick(kKakariko, side, false, kS));
    CHECK(s.writes() == 1);
}

TEST_CASE("teleport: a scene load the game reserved but has not begun (row 329: no map change event of ours then)") {
    Local here = At("DeathMountainTrail_Child", 0, 0, 0);
    CHECK_FALSE(CoopTeleport::LoadReserved(here));  // not read
    here.reserved_banc = "";
    CHECK_FALSE(CoopTeleport::LoadReserved(here));  // nothing reserved
    here.reserved_banc = "DeathMountainTrail_Child";
    CHECK_FALSE(CoopTeleport::LoadReserved(here));  // the scene we are in (left by the last load)
    here.reserved_banc = "KakarikoVillage_Child";
    CHECK(CoopTeleport::LoadReserved(here));  // the gap: the game's own loading zone or event reserved it
    here.loading_banc = true;
    CHECK_FALSE(CoopTeleport::LoadReserved(here));  // the load runs (that case is loading_banc's)
    // A trip's re-ask also waits for a reservation of another scene (the player walked into a loading zone).
    Trip trip(true);
    const Local start = At("DeathMountainTrail_Child", 0, 0, 0);
    trip.Start(2, "Camila", start, 0);
    REQUIRE(trip.Accepted(2, Target("KakarikoVillage_Child", 0, 0, 0), start, kS).start_event);
    Local other = start;
    other.reserved_banc = "DeathMountain_Child";
    for (std::uint64_t t = kS + kS / 2; t < 10 * kS; t += kS / 2) {
        CHECK_FALSE(trip.Tick(other, t).start_event);
    }
}

// fix-hv-barrier (lane NEXT2-110): down but not out runs after the teleport each frame and took every move's result, so
// a Heroes vs Villains spirit's hop was never told done and its height (X, B) stayed off after the first hop.
TEST_CASE("teleport: a move's result goes only to the one who asked it") {
    using CoopTeleport::Asker;
    CoopTeleport::MoveResult r;
    r.Ask(Asker::hv_spirit);
    r.Done(true);
    CHECK_FALSE(r.Take(Asker::dbno).has_value());  // (down but not out takes first each frame: not its move)
    const auto mine = r.Take(Asker::hv_spirit);
    REQUIRE(mine.has_value());
    CHECK(*mine);
    CHECK_FALSE(r.Take(Asker::hv_spirit).has_value());  // taken once

    r.Ask(Asker::dbno);
    r.Done(false);
    CHECK_FALSE(r.Take(Asker::hv_spirit).has_value());
    const auto theirs = r.Take(Asker::dbno);
    REQUIRE(theirs.has_value());
    CHECK_FALSE(*theirs);

    r.Ask(Asker::hv_spirit);  // a new ask drops a result nobody took
    r.Done(true);
    r.Ask(Asker::dbno);
    CHECK_FALSE(r.Take(Asker::dbno).has_value());
}
