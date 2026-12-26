// Tests for /teleport <player> (lichii/hook/coop_teleport.cpp).
#include <doctest/doctest.h>

#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_boss.h"
#include "coop_kill_gate.h"
#include "coop_quests.h"
#include "coop_rogue_pick.h"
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

TEST_CASE("teleport: a Link of the scene before is not in the new one, though it is named (first shrine elsewhere)") {
    // Run t1-trial-2030, the arena's load: "scene BarinadeStage, at -46.1 118.4 15.3, event false" for over a second.
    CoopTeleport::LinkHome home;
    Grounded g;
    std::uint64_t t = 0;
    const auto frames = [&](const char* scene, std::uint64_t link, std::uint32_t id, const Vec& at) {
        for (int i = 0; i < 12; ++i, t += kS / 10) {
            Local l = At(scene, at.x, at.y, at.z);
            if (l.scene->empty()) l.scene.reset();
            home.Look(t);
            l.not_here = !home.Here(scene, link, id);
            g.Add(l, t);
        }
    };
    const Vec old{-46.1f, 118.4f, 15.3f}, arena{42.4f, 102.0f, -98.1f};
    frames("KokiriForest_Child", 0x10, 0xbd, old);
    REQUIRE(g.Scene() == "KokiriForest_Child");
    frames("", 0x10, 0xbd, old);              // (the load: no name)
    frames("BarinadeStage", 0x10, 0xbd, old);  // the arena's name, the old Link
    CHECK(g.Scene() == "KokiriForest_Child");  // nothing taken for the arena
    frames("BarinadeStage", 0, 0, old);        // he is gone, only the copied place is left
    CHECK(g.Scene() == "KokiriForest_Child");
    frames("BarinadeStage", 0x10, 0x3c0, arena);  // the new Link, at the old one's address
    REQUIRE(g.Scene() == "BarinadeStage");
    CHECK(g.Last()->x == doctest::Approx(42.4f));
    // Home and in again, and a reload of the arena: each its own Link.
    frames("KokiriForest_Child", 0x10, 0x3c0, arena);
    CHECK(g.Scene() == "BarinadeStage");
    frames("KokiriForest_Child", 0x20, 0x568, old);
    CHECK(g.Scene() == "KokiriForest_Child");
    CHECK(home.Here("KokiriForest_Child", 0x20, 0x600));
    // Made while the scene has no name yet: the first name is his.
    CHECK_FALSE(home.Here("", 0x30, 0x868));
    CHECK(home.Here("BarinadeStage", 0x30, 0x868));
    // Not read for a moment during the load, then the old one again: still not the new scene's.
    CoopTeleport::LinkHome gap;
    CHECK(gap.Here("A", 1, 7));
    CHECK_FALSE(gap.Here("B", 1, 7));
    CHECK_FALSE(gap.Here("B", 0, 0));
    CHECK_FALSE(gap.Here("B", 1, 0));
    CHECK_FALSE(gap.Here("B", 1, 7));
    CHECK(gap.Here("B", 1, 8));
    // Not asked over a load (left the session, walked on alone, hosted again): the Link there now is that scene's.
    CHECK(gap.Here("C", 1, 9));
    // Split screen: each Link is known by itself, whichever a walk lists last while the load takes them away.
    CoopTeleport::LinkHome seats;
    CHECK(seats.Here("A", 1, 7));
    CHECK(seats.Here("A", 2, 8));
    CHECK_FALSE(seats.Here("B", 1, 7));
    CHECK_FALSE(seats.Here("B", 2, 8));
    CHECK(seats.Here("B", 1, 20));
    CHECK_FALSE(seats.Here("B", 2, 8));
    for (std::uint32_t id = 30; id < 60; ++id) CHECK(seats.Here("B", 1, id));
}

TEST_CASE("teleport: a load may keep our Link: the same actor and id, gone and back, is the new scene's (always busy)") {
    // m1-0405, game B: Player_Adult 0x1050ceac58 id 0x43d goes in the load (no name) and is back in the training ground.
    CoopTeleport::LinkHome home;
    Grounded g;
    std::uint64_t t = kS;
    Local l;
    const auto frames = [&](const char* scene, std::uint64_t link, std::uint32_t id, const Vec& at, int n = 12) {
        for (int i = 0; i < n; ++i, t += kS / 10) {
            l = At(scene, at.x, at.y, at.z);
            if (l.scene->empty()) l.scene.reset();
            home.Look(t);
            l.not_here = !home.Here(scene, link, id);
            g.Add(l, t);
        }
    };
    const Vec temple{-7.0f, 74.7f, -64.8f}, ground{-1.8f, 102.7f, 11.0f};
    frames("ForestTemple", 0x10, 0x43d, temple);
    REQUIRE(CoopTeleport::AnswerFor(l, g).accept);
    frames("", 0, 0, temple);
    frames("GerudoTrainingGround", 0x10, 0x43d, ground);
    const auto a = CoopTeleport::AnswerFor(l, g);
    REQUIRE(a.accept);
    CHECK(a.target.position[1] == doctest::Approx(102.7f));
    // Named before he goes, too: the old one is not the new scene's until he was gone.
    frames("KokiriForest_Child", 0x10, 0x43d, ground);
    CHECK_FALSE(CoopTeleport::AnswerFor(l, g).accept);
    CHECK(std::string(CoopTeleport::AnswerFor(l, g).why).find("not this scene's") != std::string::npos);
    frames("KokiriForest_Child", 0, 0, ground, 4);
    frames("KokiriForest_Child", 0x10, 0x43d, temple);
    CHECK(CoopTeleport::AnswerFor(l, g).accept);
    // One look without him is no load, however long the hitch around it.
    frames("Market_Child", 0x10, 0x43d, temple, 3);
    t += kS;
    frames("Market_Child", 0, 0, temple, 1);
    t += kS;
    frames("Market_Child", 0x10, 0x43d, temple, 3);
    CHECK(l.not_here);
    // Never for good: seen there all the time, it is his scene.
    frames("Market_Child", 0x10, 0x43d, temple, 110);
    CHECK(CoopTeleport::AnswerFor(l, g).accept);
    // A slow PC freezes in a load, the old Link there before and after: still the old one, by no rule the new scene's.
    frames("Lake_Child", 0x10, 0x43d, temple, 3);
    t += 4 * kS;
    frames("Lake_Child", 0x10, 0x43d, temple, 10);
    CHECK(l.not_here);
    t += 8 * kS;
    frames("Lake_Child", 0x10, 0x43d, temple, 10);
    CHECK(l.not_here);
    // Not asked over a load (no session): the Link there now is that scene's.
    t += 11 * kS;
    frames("Graveyard_Child", 0x10, 0x43d, ground);
    CHECK(CoopTeleport::AnswerFor(l, g).accept);
    // Split screen: both kept, in one look each time.
    CoopTeleport::LinkHome seats;
    for (int i = 0; i < 5; ++i, t += kS / 10) {
        seats.Look(t);
        CHECK(seats.Here("A", 1, 7));
        CHECK(seats.Here("A", 2, 8));
    }
    for (int i = 0; i < 5; ++i, t += kS / 10) seats.Look(t);
    seats.Look(t);
    CHECK(seats.Here("B", 1, 7));
    CHECK(seats.Here("B", 2, 8));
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

// rca-trial-bystander-0144 fix 5.1: a Link in the other world ("~" + scene) is in no place this game can load.
TEST_CASE("teleport: a Link in a Trial of Courage run's world is not gone to") {
    Trip trip;
    const Local here = At("HyruleField_Adult", 0, 0, 0);
    trip.Start(2, "Saria", here, 0);
    const auto a = trip.Accepted(2, Target("~HyruleField_Adult", 10, 2, 20), here, kS);
    CHECK_FALSE(a.scene);
    CHECK_FALSE(a.move);
    CHECK(Has(a.lines, "another world"));
    CHECK(trip.phase() == Trip::Phase::idle);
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
    // fix-arrival-no-event-0144 (rows 1150, 1079): the starts the hand table lacked get their doors' own arrival
    // (coop_arrival_events.inc), not the plain one that never began there.
    CHECK(CoopTeleport::ArrivalEvent("ZoraFountain_Child", "ZoraFountain_FromInsideJabuJabuBelly") ==
          "Dm_SY_BancChangeArrive_ZoraFountain_01");
    CHECK(CoopTeleport::ArrivalEvent("GoronCity_Child", "GoronCity_LostWoodSide_after") ==
          "Dm_SY_BancChangeArrive_GoronCity_02");
    CHECK(CoopTeleport::ArrivalEvent("GoronCity_Child", "GoronCity_LostWoodSide_before") ==
          "Dm_SY_BancChangeArrive_GoronCity_02_before");
    CHECK(CoopTeleport::ArrivalEvent("ZoraRiver_Child", "ZoraRiver_LostWoodSide") == "ZoraRiver_ArriveFromLostWood_Child");
    // Two doors to one start, one of them plain (the game pairs the plain arrival with that starter): plain.
    CHECK(CoopTeleport::ArrivalEvent("KokiriForest_Child", "KokiriForest_FrontOfLostWood") == "Dm_SY_BancChangeArrive");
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

// fix-arrival-giveup-residual-0152 (row 2104).
TEST_CASE("teleport: arrival watch: a retry the game never takes is retried, then given up with its line") {
    ArrivalWatch w;
    std::uint64_t t = ReserveAndLoad(w, 0) + ArrivalWatch::kStuckUs;
    REQUIRE(w.Tick(kNoFlag, false, false, t) == Act::retry);
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", t, true);
    CHECK(w.Tick(kNoFlag, false, false, t + ArrivalWatch::kUnseenUs - 1) == Act::none);
    t += ArrivalWatch::kUnseenUs;
    REQUIRE(w.Tick(kNoFlag, false, false, t) == Act::retry);
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", t, true);
    CHECK(w.Tick(kNoFlag, false, false, t + ArrivalWatch::kUnseenUs) == Act::gave_up);
    CHECK_FALSE(w.active());
}

TEST_CASE("teleport: arrival watch: the first arrival, late, ends the retry") {
    ArrivalWatch w;
    std::uint64_t t = ReserveAndLoad(w, 0) + ArrivalWatch::kStuckUs;
    REQUIRE(w.Tick(kKakariko, false, false, t) == Act::retry);
    CHECK(w.Tick(kKakariko, false, true, t + kS) == Act::arrived);  // while the retry waits
    CHECK_FALSE(w.active());
    t = ReserveAndLoad(w, 100 * kS) + ArrivalWatch::kStuckUs;
    REQUIRE(w.Tick(kNoFlag, false, false, t) == Act::retry);
    w.Begin("KakarikoVillage_Child", "Kakariko_MountainTrailSide", t, true);
    CHECK(w.Tick(kNoFlag, false, true, t + kS) == Act::none);  // after its ask: ours or the arrival, not known yet
    CHECK(w.Tick(kNoFlag, false, false, t + 2 * kS) == Act::arrived);
}

TEST_CASE("teleport: the game's clock stands still while its main thread does not run, but not in a load") {
    CoopTeleport::GameClock c;
    std::uint64_t wall = 50 * kS, steps = 1;
    const auto run = [&](std::uint64_t us, bool game, bool loading) {
        const std::uint64_t from = c.now();
        for (std::uint64_t end = wall + us; wall < end;) {
            wall += kS / 100;
            c.Tick(wall, game ? ++steps : steps, loading);
        }
        return c.now() - from;
    };
    c.Tick(wall, steps, false);
    CHECK(run(5 * kS, true, false) == 5 * kS);
    CHECK(run(20 * kS, false, false) < CoopTeleport::GameClock::kStallUs);  // less than the watch's 8 s
    CHECK(c.stalled());
    CHECK(run(5 * kS, true, false) == 5 * kS);
    CHECK_FALSE(c.stalled());
    CHECK(run(20 * kS, false, true) == 20 * kS);  // a load: counted
    CoopTeleport::GameClock none;                  // the cave never called: wall time
    none.Tick(kS, 0, false);
    const std::uint64_t from = none.now();
    for (int i = 1; i <= 50; ++i) none.Tick(kS + i * kS / 10, 0, false);
    CHECK_FALSE(none.stalled());
    CHECK(none.now() - from == 5 * kS);
}

// Row 2104: "stopped: the connection was lost" between the load and its arrival event emptied the game's reservation:
// no arrival event, black for good (docs/scenes.md, teleport-b3).
TEST_CASE("teleport: a trip that ends between the load and its arrival leaves the game its reservation") {
    for (const int how : {0, 2, 3}) {  // the connection lost, the partner gone, a new /teleport
        CAPTURE(how);
        Trip trip(true);
        const Local here = At("LakeHylia_Child", 0, 0, 0);
        trip.Start(2, "Rex", here, 0);
        REQUIRE(trip.Accepted(2, Target("Graveyard_Child", 1, 2, 3), here, kS).start_event);
        Local loading;
        loading.loading_banc = true;
        trip.Tick(loading, 2 * kS);
        Local there = At("Graveyard_Child", 0, 0, 0);
        there.reserved_banc = "Graveyard_Child";
        CHECK_FALSE(trip.Tick(there, 3 * kS).cancel_scene);
        const auto end = how == 3 ? trip.Start(3, "Sam", there, 4 * kS) : trip.Left(static_cast<std::uint8_t>(how));
        CHECK_FALSE(end.cancel_scene);
        CHECK_FALSE(end.ask);
        CHECK(trip.phase() == Trip::Phase::idle);
        CHECK_FALSE(trip.Tick(there, 30 * kS).cancel_scene);  // however late the arrival begins
        there.event = true;
        CHECK_FALSE(trip.Tick(there, 31 * kS).cancel_scene);
        there.event = false;
        CHECK_FALSE(trip.Tick(there, 32 * kS).cancel_scene);
        CHECK(trip.Tick(there, 32 * kS + Trip::kSettleUs).cancel_scene);  // the game left it: a later talk must not load
        CHECK_FALSE(trip.Tick(there, 40 * kS).cancel_scene);
    }
}

// The same between the map change event's reservation and its load: the event's fade is closed, the load is coming.
TEST_CASE("teleport: a trip that ends between the game's reservation and its load leaves it the reservation") {
    for (const int how : {0, 2, 3}) {  // the connection lost, the partner gone, a new /teleport
        CAPTURE(how);
        Trip trip(true);
        Local here = At("LakeHylia_Child", 0, 0, 0);
        const auto end = [&](std::uint64_t t) {
            return how == 3 ? trip.Start(3, "Sam", here, t) : trip.Left(static_cast<std::uint8_t>(how));
        };
        trip.Start(2, "Rex", here, 0);
        REQUIRE(trip.Accepted(2, Target("Graveyard_Child", 1, 2, 3), here, kS).start_event);
        here.reserved_banc = "Graveyard_Child";
        here.event = true;
        CHECK_FALSE(trip.Tick(here, 2 * kS).cancel_scene);
        CHECK_FALSE(end(3 * kS).cancel_scene);
        CHECK(trip.phase() == Trip::Phase::idle);
        CHECK_FALSE(trip.Tick(here, 6 * kS).cancel_scene);  // the event still runs
        here.event = false;
        CHECK_FALSE(trip.Tick(here, 6 * kS + kS / 30).cancel_scene);  // the gap before the load
        Local loading;
        loading.loading_banc = true;
        CHECK_FALSE(trip.Tick(loading, 7 * kS).cancel_scene);
        Local there = At("Graveyard_Child", 0, 0, 0);
        there.reserved_banc = "Graveyard_Child";
        CHECK_FALSE(trip.Tick(there, 30 * kS).cancel_scene);  // its arrival is due
        // A reservation the game never loads is emptied, or a later talk would load it.
        Trip never(true);
        here = At("LakeHylia_Child", 0, 0, 0);
        never.Start(2, "Rex", here, 0);
        never.Accepted(2, Target("Graveyard_Child", 1, 2, 3), here, kS);
        here.reserved_banc = "Graveyard_Child";
        never.Left(0);
        CHECK_FALSE(never.Tick(here, 2 * kS).cancel_scene);
        CHECK(never.Tick(here, 2 * kS + Trip::kSettleUs).cancel_scene);
        CHECK(never.Start(3, "Sam", here, 4 * kS).ask);
        // Nothing reserved yet: over at once.
        Trip early(true);
        here.reserved_banc = "";
        early.Start(2, "Rex", here, 0);
        early.Accepted(2, Target("Graveyard_Child", 1, 2, 3), here, kS);
        early.Left(0);
        CHECK(early.Tick(here, kS).cancel_scene);
        CHECK(early.phase() == Trip::Phase::idle);
    }
}

TEST_CASE("teleport: Link has not settled, and nothing is emptied, before the arrival event began") {
    Trip trip(true);
    const Local here = At("LakeHylia_Child", 0, 0, 0);
    trip.Start(2, "Rex", here, 0);
    trip.Accepted(2, Target("Graveyard_Child", 1, 2, 3), here, kS);
    Local there = At("Graveyard_Child", 0, 0, 0);
    there.reserved_banc = "Graveyard_Child";
    for (std::uint64_t t = 3 * kS; t < 20 * kS; t += kS / 2) {
        const auto a = trip.Tick(there, t);
        CHECK_FALSE(a.cancel_scene);
        CHECK_FALSE(a.ask);
    }
    there.event = true;
    trip.Tick(there, 20 * kS);
    there.event = false;
    there.reserved_banc = "";
    CHECK(trip.Tick(there, 21 * kS).game_cleared);
    CHECK(trip.Tick(there, 21 * kS + Trip::kSettleUs).ask);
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


// ---- design-unstuck-row-0143 phase 1: PlanUnstuck, UnstuckWant, FallLoop ----
namespace {

using CoopTeleport::FallLoop;
using CoopTeleport::PlanUnstuck;
using CoopTeleport::UnstuckIn;
using CoopTeleport::UnstuckNo;
using CoopTeleport::UnstuckPlan;
using CoopTeleport::UnstuckWant;

UnstuckIn Free(const char* scene, float x, float y, float z) {
    UnstuckIn in;
    in.local = At(scene, x, y, z);
    in.now_us = 1000 * kS;
    in.main_verb = 0;  // standing
    return in;
}

std::optional<UnstuckNo> No(const UnstuckIn& in) {
    const auto r = PlanUnstuck(in);
    if (const auto* no = std::get_if<UnstuckNo>(&r)) return *no;
    return std::nullopt;
}

UnstuckPlan Plan(const UnstuckIn& in) {
    const auto r = PlanUnstuck(in);
    REQUIRE(std::holds_alternative<UnstuckPlan>(r));
    return std::get<UnstuckPlan>(r);
}

} // namespace

TEST_CASE("unstuck: /unstuck is a command of its own, no argument needed") {
    const auto c = CoopTeleport::Parse("/unstuck");
    REQUIRE(c);
    CHECK(c->kind == Command::Kind::unstuck);
    const auto loud = CoopTeleport::Parse("  /UNSTUCK please ");
    REQUIRE(loud);
    CHECK(loud->kind == Command::Kind::unstuck);
    CHECK_FALSE(CoopTeleport::Parse("/unstuckx"));
    CHECK(CoopTeleport::Parse("/teleport")->kind == Command::Kind::list);  // /teleport unchanged
}

TEST_CASE("unstuck: each refusal alone (cases 1 to 7)") {
    const UnstuckIn ok = Free("IceCavern", 0, 100, 0);
    CHECK_FALSE(No(ok));
    {
        UnstuckIn in = ok;
        in.local.scene.reset();
        CHECK(No(in) == UnstuckNo::loading);
        in = ok;
        in.local.position.reset();
        CHECK(No(in) == UnstuckNo::loading);
        in = ok;
        in.local.loading_banc = true;
        CHECK(No(in) == UnstuckNo::loading);
        in = ok;
        in.local.reserved_banc = "SpiritTemple";  // a load reserved, not begun (row 329)
        CHECK(No(in) == UnstuckNo::loading);
    }
    UnstuckIn in = ok;
    in.local.event = true;
    CHECK(No(in) == UnstuckNo::event);
    in = ok;
    in.hv_round = true;
    CHECK(No(in) == UnstuckNo::round);
    in = ok;
    in.hv_spirit = true;
    CHECK(No(in) == UnstuckNo::round);
    for (const std::int32_t verb : {234, 141, 85}) {
        in = ok;
        in.main_verb = verb;
        CHECK(No(in) == UnstuckNo::down);
    }
    in = ok;
    in.down_view = true;
    CHECK(No(in) == UnstuckNo::down);
    in = ok;
    in.carried = true;
    CHECK(No(in) == UnstuckNo::carried);
    in = ok;
    in.carrying = true;
    CHECK(No(in) == UnstuckNo::carrying);
    for (const std::int32_t verb : {33, 24, 70, 35, 114, 156, 159}) {  // Fall (short), Ride, Climb, Slide ...
        in = ok;
        in.main_verb = verb;
        CHECK(No(in) == UnstuckNo::not_ground);
    }
    in = ok;
    in.main_verb.reset();  // an unread verb counts as ground (as the boss pull)
    CHECK_FALSE(No(in));
    CHECK(CoopTeleport::UnstuckLine(UnstuckNo::not_ground, ok) == "unstuck: stand on the ground first");
    CHECK(CoopTeleport::UnstuckLine(UnstuckNo::event, ok) == "unstuck: not during a cutscene or a talk");
}

TEST_CASE("unstuck phase 3: swim, dive and a fall held 3 s are let through, the switch off refuses them") {
    const UnstuckIn ok = Free("IceCavern", 0, 100, 0);
    for (const std::int32_t verb : {84, 18}) {  // Swim, WaterDive
        UnstuckIn in = ok;
        in.main_verb = verb;
        CHECK_FALSE(No(in));
        CHECK(Plan(in).place.y == Plan(ok).place.y);  // the same entrance as on the ground
        in.swim_fall = false;
        CHECK(No(in) == UnstuckNo::not_ground);
    }
    UnstuckIn fall = ok;
    fall.main_verb = 33;
    fall.verb_since_us = 0;  // not known: never long
    CHECK(No(fall) == UnstuckNo::not_ground);
    fall.verb_since_us = fall.now_us - CoopTeleport::kUnstuckLongFallUs + 1;
    CHECK(No(fall) == UnstuckNo::not_ground);
    fall.verb_since_us = fall.now_us - CoopTeleport::kUnstuckLongFallUs;
    CHECK_FALSE(No(fall));
    fall.swim_fall = false;
    CHECK(No(fall) == UnstuckNo::not_ground);
    fall.swim_fall = true;
    fall.verb_since_us = fall.now_us + kS;  // a clock behind: not long
    CHECK(No(fall) == UnstuckNo::not_ground);
    for (const std::int32_t verb : {24, 70, 35, 114, 156, 159}) {  // still refused when long held
        UnstuckIn in = ok;
        in.main_verb = verb;
        in.verb_since_us = in.now_us - 10 * kS;
        CHECK(No(in) == UnstuckNo::not_ground);
    }
    // the order holds: cooldown before case 7, case 7's refusal unchanged
    UnstuckIn swim = ok;
    swim.main_verb = 84;
    swim.last_move_us = swim.now_us - kS;
    CHECK(No(swim) == UnstuckNo::cooldown);
    // the fall loop still waits for a ground verb (the game's own respawn ended)
    CHECK(CoopTeleport::FallHeld(swim));
    swim.last_move_us = 0;
    CHECK(CoopTeleport::FallHeld(swim));
    CHECK_FALSE(CoopTeleport::FallHeld(ok));
}

TEST_CASE("unstuck: the first case that applies wins") {
    UnstuckIn in = Free("IceCavern", 0, 100, 0);
    in.local.loading_banc = true;
    in.local.event = true;
    CHECK(No(in) == UnstuckNo::loading);
    in.local.loading_banc = false;
    in.hv_round = true;
    CHECK(No(in) == UnstuckNo::event);
    in.local.event = false;
    in.main_verb = 234;
    CHECK(No(in) == UnstuckNo::round);
    in.hv_round = false;
    in.carried = true;
    CHECK(No(in) == UnstuckNo::down);
    in.main_verb = 33;
    in.last_move_us = in.now_us - kS;
    CHECK(No(in) == UnstuckNo::carried);
    in.carried = false;
    CHECK(No(in) == UnstuckNo::cooldown);  // before "stand on the ground first"
    in.last_move_us = 0;
    CHECK(No(in) == UnstuckNo::not_ground);
}

TEST_CASE("unstuck: PvP: refused 15 s after a PvP hit, on the server's clock") {
    UnstuckIn in = Free("IceCavern", 0, 100, 0);
    in.pvp_on = true;
    in.pvp_hurt_server_us = 100 * kS;
    in.server_now_us = 100 * kS + 14'900'000;
    in.now_us = 5 * kS;  // the local clock plays no part (review fix 4)
    CHECK(No(in) == UnstuckNo::pvp_hit);
    in.server_now_us = 115 * kS;
    CHECK_FALSE(No(in));
    in.server_now_us = 100 * kS + kS;
    in.pvp_on = false;  // no PvP switch: a hit never holds it
    CHECK_FALSE(No(in));
    in.pvp_on = true;
    in.server_now_us = 0;  // clock not known: not refused
    CHECK_FALSE(No(in));
    in.server_now_us = 101 * kS;
    in.pvp_hurt_server_us = 0;  // never hurt
    CHECK_FALSE(No(in));
}

TEST_CASE("unstuck: cooldown: refused at 29.9 s after a move, free at 30 s") {
    UnstuckIn in = Free("IceCavern", 0, 100, 0);
    in.last_move_us = 500 * kS;
    in.now_us = in.last_move_us + 29'900'000;
    CHECK(No(in) == UnstuckNo::cooldown);
    CHECK(CoopTeleport::UnstuckLine(UnstuckNo::cooldown, in) == "unstuck: wait 1 s");
    in.now_us = in.last_move_us + kS;
    CHECK(CoopTeleport::UnstuckLine(UnstuckNo::cooldown, in) == "unstuck: wait 29 s");
    in.now_us = in.last_move_us + CoopTeleport::kUnstuckCooldownUs;
    CHECK_FALSE(No(in));
    // A refusal never starts it: PlanUnstuck reads the last move only; the hook sets it after a move it asked
    in.last_move_us = 0;
    in.local.event = true;
    CHECK(No(in) == UnstuckNo::event);
    in.local.event = false;
    CHECK_FALSE(No(in));
}

TEST_CASE("unstuck: 8a: a fight here and our game made its boss: our own arrival spot of the room") {
    for (const auto& room : CoopBoss::Rooms()) {
        INFO(room.scene);
        UnstuckIn in = Free(std::string(room.scene).c_str(), room.arrive.x + 3, room.arrive.y, room.arrive.z);
        in.fight_room = &room;
        in.boss_made = true;
        in.local.fighting = true;
        for (const std::uint8_t self : {1, 5, 9}) {
            in.self = self;
            const UnstuckPlan p = Plan(in);
            const CoopBoss::Vec want = CoopBoss::ArrivalFor(room, self);
            CHECK(p.kind == UnstuckPlan::Kind::fight_arrival);
            CHECK(p.place.x == want.x);
            CHECK(p.place.y == want.y);
            CHECK(p.place.z == want.z);
            CHECK(CoopTeleport::UnstuckDoneLine(p) == "unstuck: at your spot in the boss room");
        }
        // A fight room of another scene is no fight here
        UnstuckIn other = Free("IceCavern", 0, 100, 0);
        other.fight_room = &room;
        other.boss_made = true;
        if (room.scene != "IceCavern") CHECK(Plan(other).kind == UnstuckPlan::Kind::entrance);
    }
}

TEST_CASE("unstuck: 8b: our game has not made the boss: a start point outside the room, never its own start") {
    int planned = 0;
    for (const auto& room : CoopBoss::Rooms()) {
        if (CoopBoss::AppearBodies(room).empty()) continue;  // (Gohma: placed, always made)
        for (const std::optional<bool> made : {std::optional<bool>(false), std::optional<bool>()}) {
            INFO(room.scene);
            UnstuckIn in = Free(std::string(room.scene).c_str(), room.arrive.x, room.arrive.y, room.arrive.z);
            in.fight_room = &room;
            in.boss_made = made;
            const auto r = PlanUnstuck(in);
            if (const auto* no = std::get_if<UnstuckNo>(&r)) {
                CHECK(*no == UnstuckNo::no_entrance);
                continue;
            }
            const UnstuckPlan& p = std::get<UnstuckPlan>(r);
            ++planned;
            CHECK(p.kind == UnstuckPlan::Kind::entrance);
            CHECK(p.walk_in);
            CHECK(p.start != room.start);
            CHECK_FALSE(CoopBoss::Inside(room, CoopBoss::Vec{p.place.x, p.place.y, p.place.z}));
            CHECK(CoopTeleport::UnstuckDoneLine(p) ==
                  "unstuck: at the entrance of this place: walk in through the boss door");
        }
    }
    CHECK(planned > 0);
}

// fix-respawn-no-escape: a respawn "to the entrance" in the middle of a boss fight left the game's NoEscape box:
// "Cannot exit right now." and a warp back in (seen in Morpha's fight: the move to the temple's entrance, then the box).
TEST_CASE("teleport: the respawn never leaves a boss fight's room") {
    using CoopTeleport::EntranceRespawn;
    using CoopTeleport::PlanEntranceRespawn;
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        CAPTURE(room.scene);
        Local in = At(std::string(room.scene).c_str(), room.arrive.x, room.arrive.y, room.arrive.z);
        in.fighting = true;
        for (const std::uint8_t self : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{16}}) {
            for (const CoopBoss::Room* fight : {&room, static_cast<const CoopBoss::Room*>(nullptr)}) {  // null: the outro
                const auto plan = PlanEntranceRespawn(in, fight, self, true);
                REQUIRE(plan);
                CHECK(plan->kind == EntranceRespawn::Kind::fight_arrival);
                CHECK(plan->start.empty());  // no map change out of it either
                REQUIRE(plan->place);
                CHECK(CoopBoss::Inside(room, CoopBoss::Vec{plan->place->x, plan->place->y, plan->place->z}));
            }
        }
        // A partner's fight, our phase not read, and we lie in its room: the same.
        in.fighting = false;
        CHECK(PlanEntranceRespawn(in, &room, 2, true)->kind == EntranceRespawn::Kind::fight_arrival);
        // Down far outside the door while they fight: the entrance, never pulled into the fight.
        const Local out = At(std::string(room.scene).c_str(), 500, 500, 500);
        const auto outside = PlanEntranceRespawn(out, &room, 2, true);
        REQUIRE(outside);
        CHECK(outside->kind == EntranceRespawn::Kind::entrance);
        CHECK_FALSE(CoopBoss::Inside(room, CoopBoss::Vec{outside->place->x, outside->place->y, outside->place->z}));
        // No fight here (the boss beaten): the entrance.
        CHECK(PlanEntranceRespawn(in)->kind == EntranceRespawn::Kind::entrance);
    }
}

// Lane run NEXT2-301: "no intro: the fight has begun here" is a guess by time. Our game had not made Morpha; the move to
// the arrival spot, right at the asker of the boss's appear event, started that event.
TEST_CASE("teleport: the respawn never moves us past the door of a boss our game has not made") {
    using CoopTeleport::EntranceRespawn;
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        CAPTURE(room.scene);
        Local in = At(std::string(room.scene).c_str(), room.arrive.x, room.arrive.y, room.arrive.z);
        for (const bool fighting : {true, false}) {  // our guess; a partner's real fight, ours not made
            in.fighting = fighting;
            const CoopBoss::Room* const fight = fighting ? nullptr : &room;
            for (const std::optional<bool> made : {std::optional<bool>(false), std::optional<bool>()}) {
                const auto plan = CoopTeleport::PlanEntranceRespawn(in, fight, 2, made);
                REQUIRE(plan);
                if (CoopBoss::AppearBodies(room).empty()) {  // Gohma: placed, always there
                    CHECK(plan->kind == EntranceRespawn::Kind::fight_arrival);
                    continue;
                }
                CHECK(plan->kind == EntranceRespawn::Kind::entrance);
                REQUIRE(plan->place);
                CHECK_FALSE(CoopBoss::Inside(room, CoopBoss::Vec{plan->place->x, plan->place->y, plan->place->z}));
            }
        }
    }
}

TEST_CASE("teleport: the respawn stays in a fight's no-escape box") {
    using CoopTeleport::EntranceRespawn;
    const auto at_step = [](std::uint32_t quest, const char* step) {
        return [=](std::uint32_t h) {
            return h == quest ? std::optional<std::uint32_t>(coop::host::flag_hash(step)) : std::nullopt;
        };
    };
    for (const CoopQuests::FightBox& box : CoopQuests::FightBoxes()) {
        CAPTURE(box.scene);
        CAPTURE(box.step);
        if (box.quest != CoopQuests::kDefeatGanon) {  // (each game's own: no row in Quests())
            const CoopQuests::Quest* quest = CoopQuests::Find(box.quest);
            REQUIRE(quest);
            CHECK(CoopQuests::Rank(*quest, coop::host::flag_hash(box.step)));
        }
        const auto held = at_step(box.quest, box.step);
        Local in = At(box.scene, box.x, box.y, box.z);
        in.fight_box = CoopQuests::BoxAround(held, box.scene, box.x, box.y, box.z);
        REQUIRE(in.fight_box == &box);
        const auto plan = CoopTeleport::PlanEntranceRespawn(in, nullptr, 2);
        REQUIRE(plan);
        CHECK(plan->kind == EntranceRespawn::Kind::in_place);
        CHECK(plan->start.empty());
        CHECK(plan->place->x == box.x);
        // Out of the box, in another scene, or the quest past the fight: not held, whatever the step says.
        CHECK(CoopQuests::BoxAround(held, box.scene, box.x + box.sx, box.y, box.z) == nullptr);
        CHECK(CoopQuests::BoxAround(held, "HyruleField", box.x, box.y, box.z) == nullptr);
        CHECK(CoopQuests::BoxAround(at_step(box.quest, "Complete"), box.scene, box.x, box.y, box.z) == nullptr);
    }
    // Volvagia's box is armed as Link walks in, before the asker makes him: up where we lay, no intro, no way out.
    Local early = At("FireTemple", -52.0f, 103.2f, 0.0f);
    early.fight_box = CoopQuests::BoxAround(at_step(0xeea87aecu, "DefeatBoss"), "FireTemple", -52.0f, 103.2f, 0.0f);
    CHECK(early.fight_box != nullptr);
    const auto up = CoopTeleport::PlanEntranceRespawn(early, CoopBoss::RoomOfScene("FireTemple"), 2, false);
    REQUIRE(up);
    CHECK(up->kind == EntranceRespawn::Kind::in_place);
    // Lane run NEXT2-306: Morpha's box is armed one step before her intro makes her; the entrance was out of it.
    const auto safety = at_step(0x560a64afu, "Step07_1_Safety");
    Local pool = At("WaterTemple", -4.5f, 131.4f, -69.7f);
    pool.fighting = true;  // the guess by time
    pool.fight_box = CoopQuests::BoxAround(safety, "WaterTemple", -4.5f, 131.4f, -69.7f);
    REQUIRE(pool.fight_box != nullptr);
    CHECK_FALSE(pool.fight_box->Inside(-4.5f, 118.6f, 43.61f));  // the temple's entrance
    CHECK(CoopTeleport::PlanEntranceRespawn(pool, nullptr, 2, false)->kind == EntranceRespawn::Kind::in_place);
    // She is there: the arrival spot, as before.
    CHECK(CoopTeleport::PlanEntranceRespawn(pool, nullptr, 2, true)->kind == EntranceRespawn::Kind::fight_arrival);
    // The saved step behind the quest manager's own (it takes no fight step from co-op): either one holds us.
    const auto unread = [](std::uint32_t) { return std::optional<std::uint32_t>(); };
    const std::uint32_t manager = coop::host::flag_hash("SageOfWater");
    CHECK(CoopQuests::BoxAround(unread, "WaterTemple", -4.5f, 131.4f, -69.7f, at_step(manager, "Step07_1_Safety")) ==
          pool.fight_box);
    // The log says why there is no box: the steps read, and whether we lie in one.
    const auto why = CoopQuests::BoxReport(at_step(0x5bca02a6u, "Step11"), "InsideJabuJabuBelly", -32.0f, 91.0f, -93.0f,
                                           unread);
    CHECK(why == "Get_StoneOfWater saved Step11, live not read; in the box of Step12");
    CHECK(CoopQuests::BoxReport(unread, "HyruleField", 0, 0, 0, unread).empty());
    // Dark Link's step checks no box in the game: the entrance as before.
    CHECK(CoopQuests::BoxAround(at_step(0x560a64afu, "Step07_00"), "WaterTemple", -78, 128, -63) == nullptr);
}

// Ganondorf and Ganon have no CoopBoss::Room, and their box is entered by their events, not by a Challenge row's setting:
// the entrance of each scene lies outside it.
TEST_CASE("teleport: the respawn stays in Ganondorf's and Ganon's no-escape box") {
    using CoopTeleport::EntranceRespawn;
    struct Fight {
        const char* scene;
        const char* step;
        float x, y, z;     // in the fight
        float ex, ey, ez;  // the scene's entrance (coop_start_points.inc)
    };
    const Fight fights[] = {
        {"InsideGanonCastle", "Step05", 0.01f, 171.05f, -11.31f, 0.04f, 110.25f, 91.59f},
        {"FinalBattleField", "Step08", 11.79f, 100.05f, -1.07f, 28.19f, 99.98f, -0.82f},
        {"FinalBattleField", "Step09", 11.79f, 100.05f, -1.07f, 28.19f, 99.98f, -0.82f},
    };
    CHECK(coop::host::flag_hash("Step05") == CoopQuests::kGanondorfFight);
    CHECK(coop::host::flag_hash("Defeat_Ganon") == CoopQuests::kDefeatGanonName);
    const auto unread = [](std::uint32_t) { return std::optional<std::uint32_t>(); };
    for (const Fight& f : fights) {
        CAPTURE(f.scene);
        CAPTURE(f.step);
        const auto at = [&](std::uint32_t quest, const char* step) {
            return [=](std::uint32_t h) {
                return h == quest ? std::optional<std::uint32_t>(coop::host::flag_hash(step)) : std::nullopt;
            };
        };
        const auto saved = at(CoopQuests::kDefeatGanon, f.step);
        const auto live = at(CoopQuests::kDefeatGanonName, f.step);
        Local in = At(f.scene, f.x, f.y, f.z);
        in.fighting = true;
        CHECK(CoopTeleport::PlanEntranceRespawn(in, nullptr, 2)->kind == EntranceRespawn::Kind::entrance);  // no box on
        in.fight_box = CoopQuests::BoxAround(saved, f.scene, f.x, f.y, f.z);
        REQUIRE(in.fight_box);
        CHECK_FALSE(in.fight_box->Inside(f.ex, f.ey, f.ez));
        CHECK(CoopQuests::BoxAround(unread, f.scene, f.x, f.y, f.z, live) != nullptr);  // the quest manager's alone
        CHECK(CoopTeleport::PlanEntranceRespawn(in, nullptr, 2)->kind == EntranceRespawn::Kind::in_place);
        CHECK(CoopQuests::BoxAround(at(CoopQuests::kDefeatGanon, "Step06"), f.scene, f.x, f.y, f.z) == nullptr);
        const auto why = CoopQuests::BoxReport(at(CoopQuests::kDefeatGanon, "Step04"), f.scene, f.x, f.y, f.z, live);
        CHECK(why.find("Defeat_Ganon saved not in a fight, live " + std::string(f.step)) == 0);
    }
}

TEST_CASE("teleport: every boss room has its no-escape box") {
    struct Armed {
        const char* scene;
        std::uint32_t quest;
        std::vector<const char*> steps;
        float x, y, z;  // the game's own StartPos of that fight
    };
    const std::vector<Armed> rooms = {
        {"InsideTheDekuTree", 0x7d776b61u, {"GoToBossRoom", "DefeatBoss"}, 6.67f, 47.0f, 67.63f},
        {"DodongoCavern", 0x1002b466u, {"BossBattle"}, 24.0f, 73.41f, -77.6f},
        {"InsideJabuJabuBelly", 0x5bca02a6u, {"Step13_01"}, 42.39f, 102.01f, -98.13f},
        {"ForestTemple", 0xa9632ccau, {"Step07", "Step08"}, -5.99f, 74.69f, -66.02f},
        {"FireTemple", 0xeea87aecu, {"DefeatBoss"}, -64.5f, 102.5f, 0.0f},
        {"WaterTemple", 0x560a64afu, {"Step07_1_Safety", "Step07_2"}, -4.5f, 131.36f, -75.3f},
        {"ShadowTemple", 0x7a91dbd5u, {"DefeatBoss"}, -138.33f, -11.46f, 22.02f},
        {"SpiritTemple", 0x19189e9du, {"Step08", "Step09", "Step09_01"}, 0.46f, 136.17f, -75.92f},
        {"BottomOfTheWell", 0x7a5b9537u, {"step04"}, 3.61f, 92.37f, -97.19f},
    };
    for (const Armed& room : rooms) {
        for (const char* step : room.steps) {
            CAPTURE(room.scene);
            CAPTURE(step);
            const auto value = [&](std::uint32_t h) {
                return h == room.quest ? std::optional<std::uint32_t>(coop::host::flag_hash(step)) : std::nullopt;
            };
            CHECK(CoopQuests::BoxAround(value, room.scene, room.x, room.y, room.z) != nullptr);
        }
    }
}

TEST_CASE("unstuck: 8c: our boss fight with no room of it here is refused") {
    UnstuckIn in = Free("IceCavern", 0, 100, 0);
    in.local.fighting = true;
    CHECK(No(in) == UnstuckNo::boss_fight);
    CHECK(CoopTeleport::UnstuckLine(UnstuckNo::boss_fight, in) == "unstuck: not during your boss fight");
}

TEST_CASE("unstuck: 8d: the entrance respawn's start point, Spirit Temple and Ice Cavern only their front door") {
    // a scene of one kind: the same place as the entrance respawn
    UnstuckIn in = Free("InsideTheDekuTree", 10, 0, 10);
    const auto respawn = CoopTeleport::PlanEntranceRespawn(in.local);
    REQUIRE(respawn);
    REQUIRE(respawn->place);
    const UnstuckPlan p = Plan(in);
    CHECK(p.kind == UnstuckPlan::Kind::entrance);
    CHECK_FALSE(p.walk_in);
    CHECK(p.start == respawn->start);
    CHECK(p.place.x == respawn->place->x);
    CHECK(p.place.y == respawn->place->y);
    CHECK(p.place.z == respawn->place->z);
    CHECK(CoopTeleport::UnstuckDoneLine(p) == "unstuck: at the entrance of this place");
    // review fix 2: standing at the hand / back-door exits, still the front door (never a forward skip)
    CHECK(Plan(Free("SpiritTemple", -55.75f, 132.12f, 39.25f)).start == "SpiritTemple_Entrance");
    CHECK(Plan(Free("SpiritTemple", 55.75f, 132.12f, 39.25f)).start == "SpiritTemple_Entrance");
    CHECK(Plan(Free("IceCavern", -46.87f, 97.56f, 68.70f)).start == "IceCavern_FromZoraFountain");
    // (the entrance respawn itself is unchanged: it still takes the nearest)
    CHECK(CoopTeleport::PlanEntranceRespawn(At("IceCavern", -46.87f, 97.56f, 68.70f))->start ==
          "IceCavern_FromZoraFountain_Backdoor");
    CHECK(No(Free("NoSuchScene", 0, 0, 0)) == UnstuckNo::no_entrance);
}

TEST_CASE("unstuck: the press waits for the menu to close, at most 10 s, a form is left first") {
    UnstuckWant w;
    const std::optional<std::string> scene = "IceCavern";
    CHECK(w.Tick(false, false, false, scene, 0) == UnstuckWant::Step::none);
    w.Press(100 * kS, scene);
    CHECK(w.Tick(true, false, false, scene, 101 * kS) == UnstuckWant::Step::wait);
    CHECK(w.Tick(true, false, false, scene, 109 * kS + 900'000) == UnstuckWant::Step::wait);
    CHECK(w.Tick(false, false, false, scene, 109 * kS + 950'000) == UnstuckWant::Step::go);
    CHECK_FALSE(w.Pending());
    CHECK(w.Tick(false, false, false, scene, 110 * kS) == UnstuckWant::Step::none);
    // dropped at 10 s under a menu
    w.Press(200 * kS, scene);
    CHECK(w.Tick(true, false, false, scene, 205 * kS) == UnstuckWant::Step::wait);
    CHECK(w.Tick(true, false, false, scene, 210 * kS) == UnstuckWant::Step::dropped_menu);
    CHECK(w.Tick(false, false, false, scene, 211 * kS) == UnstuckWant::Step::none);
    // formed: leave the form once, wait for it to end, then the plan
    w.Press(300 * kS, scene);
    CHECK(w.Tick(false, true, false, scene, 301 * kS) == UnstuckWant::Step::end_form);
    CHECK(w.Tick(false, true, false, scene, 302 * kS) == UnstuckWant::Step::wait);
    CHECK(w.Tick(false, false, false, scene, 303 * kS) == UnstuckWant::Step::go);
    w.Press(400 * kS, scene);
    CHECK(w.Tick(false, true, false, scene, 401 * kS) == UnstuckWant::Step::end_form);
    CHECK(w.Tick(false, true, false, scene, 410 * kS) == UnstuckWant::Step::dropped_form);
    // a scene change or a load drops it
    w.Press(500 * kS, scene);
    CHECK(w.Tick(true, false, false, std::string("SpiritTemple"), 501 * kS) == UnstuckWant::Step::dropped_scene);
    w.Press(600 * kS, scene);
    CHECK(w.Tick(true, false, true, scene, 601 * kS) == UnstuckWant::Step::dropped_scene);
}

TEST_CASE("unstuck: void falls: one count per PreAbyss edge, 30 s window, per scene (phase 1 logs only)") {
    FallLoop f;
    const std::optional<std::string> scene = "IceCavern";
    CHECK_FALSE(f.Add(0, scene, 1 * kS));
    CHECK(f.Add(156, scene, 2 * kS) == 1);
    CHECK_FALSE(f.Add(156, scene, 2 * kS + 16'000));  // still the same fall
    CHECK_FALSE(f.Add(std::nullopt, scene, 3 * kS));  // unread: no edge, the fall is kept
    CHECK_FALSE(f.Add(156, scene, 3 * kS + 16'000));
    CHECK_FALSE(f.Add(0, scene, 5 * kS));
    CHECK(f.Add(156, scene, 6 * kS) == 2);
    CHECK_FALSE(f.Due());
    CHECK_FALSE(f.Add(0, scene, 7 * kS));
    CHECK(f.Add(156, scene, 8 * kS) == 3);
    CHECK(f.Due());
    CHECK_FALSE(f.Add(0, scene, 33 * kS));  // the first two leave the window
    CHECK(f.Add(156, scene, 37 * kS) == 2);
    CHECK_FALSE(f.Add(0, std::string("SpiritTemple"), 38 * kS));  // another scene empties it
    CHECK(f.Add(156, std::string("SpiritTemple"), 39 * kS) == 1);
}

// ---- design-unstuck-row-0143 phase 2: the fall loop acts ----
using CoopTeleport::FallOther;
using CoopTeleport::FallRescue;

TEST_CASE("unstuck fall loop: 3 void-outs in 30 s are due, 3 in 31 s are not") {
    const std::optional<std::string> scene = "IceCavern";
    FallLoop f;
    f.Add(156, scene, 0 * kS);
    f.Add(0, scene, 1 * kS);
    f.Add(156, scene, 10 * kS);
    f.Add(0, scene, 11 * kS);
    CHECK(f.Add(156, scene, 29 * kS) == 3);
    CHECK(f.Due());
    FallLoop g;
    g.Add(156, scene, 0 * kS);
    g.Add(0, scene, 1 * kS);
    g.Add(156, scene, 15 * kS);
    g.Add(0, scene, 16 * kS);
    CHECK(g.Add(156, scene, 31 * kS) == 2);  // the first left the window
    CHECK_FALSE(g.Due());
}

TEST_CASE("unstuck fall loop: a verb 156 held for many frames is one edge, a scene change empties, Clear ends it") {
    const std::optional<std::string> scene = "IceCavern";
    FallLoop f;
    CHECK(f.Add(156, scene, 1 * kS) == 1);
    for (int i = 1; i < 200; ++i) CHECK_FALSE(f.Add(156, scene, 1 * kS + i * 16'000));
    f.Add(0, scene, 5 * kS);
    f.Add(156, scene, 6 * kS);
    f.Add(0, scene, 7 * kS);
    f.Add(156, scene, 8 * kS);
    REQUIRE(f.Due());
    f.Add(0, std::string("SpiritTemple"), 9 * kS);
    CHECK_FALSE(f.Due());
    f.Add(156, scene, 10 * kS);
    f.Add(0, scene, 11 * kS);
    f.Add(156, scene, 12 * kS);
    f.Add(0, scene, 13 * kS);
    f.Add(156, scene, 14 * kS);
    REQUIRE(f.Due());
    f.Clear();  // a placing done
    CHECK_FALSE(f.Due());
}

TEST_CASE("unstuck fall loop: due stays 30 s for a hold-off (the game's respawn first), then is given up") {
    const std::optional<std::string> scene = "IceCavern";
    FallLoop f;
    f.Add(156, scene, 0 * kS);
    f.Add(0, scene, 1 * kS);
    f.Add(156, scene, 2 * kS);
    f.Add(0, scene, 3 * kS);
    f.Add(156, scene, 28 * kS);
    REQUIRE(f.Due());
    f.Add(0, scene, 33 * kS);  // the first edges left the window: still due (the respawn runs)
    CHECK(f.Due());
    f.Add(0, scene, 57 * kS);
    CHECK(f.Due());
    f.Add(0, scene, 58 * kS);  // 30 s held off
    CHECK_FALSE(f.Due());
}

TEST_CASE("unstuck fall loop: the nearest partner in our scene, another scene is never asked") {
    const auto here = At("IceCavern", 0, 0, 0);
    std::vector<FallOther> others{
        {2, "Saria", std::string("IceCavern"), Vec{50, 0, 0}},
        {3, "Sam", std::string("ZorasFountain"), Vec{1, 0, 0}},
        {4, "Far", std::string("IceCavern"), Vec{300, 0, 0}},
        {5, "Unknown", std::nullopt, Vec{2, 0, 0}},
        {6, "NoPlace", std::string("IceCavern"), std::nullopt},
        {1, "Me", std::string("IceCavern"), Vec{0, 0, 0}},
    };
    const auto p = CoopTeleport::NearestPartner(here, others, 1);
    REQUIRE(p);
    CHECK(p->number == 2);
    const std::vector<FallOther> elsewhere{{3, "Sam", std::string("ZorasFountain"), Vec{1, 0, 0}}};
    CHECK_FALSE(CoopTeleport::NearestPartner(here, elsewhere, 1));
}

TEST_CASE("unstuck fall loop: held off by a load, an event, a round, down, carried, or the respawn's own verb") {
    const UnstuckIn ok = Free("IceCavern", 0, 100, 0);
    CHECK_FALSE(CoopTeleport::FallHeld(ok));
    UnstuckIn in = ok;
    in.local.event = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.hv_round = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.hv_spirit = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.down_view = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.carried = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.main_verb = 156;  // PreAbyss: the game's own respawn still runs
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.local.loading_banc = true;
    CHECK(CoopTeleport::FallHeld(in));
    in = ok;
    in.last_move_us = in.now_us - kS;  // the cooldown is ignored by the fall loop
    CHECK_FALSE(CoopTeleport::FallHeld(in));
}

TEST_CASE("unstuck fall loop: a same-scene partner is asked first, refused, no answer or none: the target") {
    const FallOther saria{2, "Saria", std::string("IceCavern"), Vec{5, 0, 0}};
    {
        FallRescue r;  // not due (solo never counts): nothing
        CHECK(r.Tick(false, false, saria, std::nullopt, 0).kind == FallRescue::Kind::none);
        CHECK(r.Tick(true, true, saria, std::nullopt, 0).kind == FallRescue::Kind::none);  // held off
    }
    {
        FallRescue r;
        const auto s = r.Tick(true, false, saria, std::nullopt, 1 * kS);
        CHECK(s.kind == FallRescue::Kind::ask);
        REQUIRE(s.partner);
        CHECK(s.partner->number == 2);
        CHECK(r.Asking());
        CHECK(r.Tick(true, false, std::nullopt, std::nullopt, 2 * kS).kind == FallRescue::Kind::none);  // waiting
        const auto done = r.Tick(true, false, std::nullopt, true, 3 * kS);
        CHECK(done.kind == FallRescue::Kind::beside);
        REQUIRE(done.partner);
        CHECK(done.partner->name == "Saria");
        CHECK_FALSE(r.Asking());
    }
    {
        FallRescue r;  // refused, or an answer from another scene (the trip ends with no move): the target
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        CHECK(r.Tick(true, false, std::nullopt, false, 2 * kS).kind == FallRescue::Kind::to_target);
    }
    {
        FallRescue r;  // no answer in time
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        CHECK(r.Tick(true, false, std::nullopt, std::nullopt, 1 * kS + FallRescue::kAnswerUs - 1).kind ==
              FallRescue::Kind::none);
        CHECK(r.Tick(true, false, std::nullopt, std::nullopt, 1 * kS + FallRescue::kAnswerUs).kind ==
              FallRescue::Kind::to_target);
    }
    {
        FallRescue r;  // nobody in our scene
        CHECK(r.Tick(true, false, std::nullopt, std::nullopt, 1 * kS).kind == FallRescue::Kind::to_target);
    }
}

TEST_CASE("unstuck fall loop: an ask that fails during an event waits for its end, then the target (0152)") {
    const FallOther saria{2, "Saria", std::string("IceCavern"), Vec{5, 0, 0}};
    UnstuckIn in = Free("IceCavern", 0, 100, 0);
    in.local.event = true;
    const bool held = CoopTeleport::FallHeld(in);
    REQUIRE(held);
    {
        FallRescue r;  // the answer comes in our cutscene (Trip::Accepted refuses it): one result, kept
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        CHECK(r.Tick(true, held, std::nullopt, false, 2 * kS).kind == FallRescue::Kind::none);
        CHECK(r.Asking());
        CHECK(r.Tick(true, held, std::nullopt, std::nullopt, 40 * kS).kind == FallRescue::Kind::none);
        const auto s = r.Tick(true, false, saria, std::nullopt, 41 * kS);
        CHECK(s.kind == FallRescue::Kind::to_target);
        CHECK(s.why == FallRescue::Why::refused);
        CHECK_FALSE(r.Asking());
    }
    {
        FallRescue r;  // the time runs out in the cutscene
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        CHECK(r.Tick(true, held, std::nullopt, std::nullopt, 1 * kS + FallRescue::kAnswerUs).kind ==
              FallRescue::Kind::none);
        const auto s = r.Tick(true, false, std::nullopt, std::nullopt, 20 * kS);
        CHECK(s.kind == FallRescue::Kind::to_target);
        CHECK(s.why == FallRescue::Why::no_answer);
    }
    {
        FallRescue r;  // a late move beside them still counts: no second move to the target
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        r.Tick(true, held, std::nullopt, std::nullopt, 12 * kS);
        CHECK(r.Tick(true, held, std::nullopt, true, 13 * kS).kind == FallRescue::Kind::beside);
        CHECK_FALSE(r.Asking());
    }
    {
        FallRescue r;  // teleport off: the target next, the partner is not asked again every frame
        r.Tick(true, false, saria, std::nullopt, 1 * kS);
        r.NotAsked();
        const auto s = r.Tick(true, false, saria, std::nullopt, 1 * kS + 16'000);
        CHECK(s.kind == FallRescue::Kind::to_target);
        CHECK(s.why == FallRescue::Why::not_asked);
    }
}

TEST_CASE("unstuck fall loop: an event longer than the window does not use the loop up (0152)") {
    const std::optional<std::string> scene = "IceCavern";
    FallLoop f;
    f.Add(156, scene, 1 * kS);
    f.Add(0, scene, 2 * kS);
    f.Add(156, scene, 3 * kS);
    f.Add(0, scene, 4 * kS);
    f.Add(156, scene, 5 * kS);
    REQUIRE(f.Due());
    for (int t = 6; t <= 65; ++t) f.Add(0, scene, t * kS, true);  // a minute of cutscene
    CHECK(f.Due());
    f.Add(0, scene, 94 * kS);
    CHECK(f.Due());
    f.Add(0, scene, 95 * kS);  // 30 s outside the event: given up as before
    CHECK_FALSE(f.Due());

    FallLoop left;  // due, then out of the session for minutes and back in the same scene during an event: given up
    for (int t = 1; t <= 5; ++t) left.Add(t % 2 != 0 ? 156 : 0, scene, t * kS);
    REQUIRE(left.Due());
    left.Add(0, scene, 300 * kS, true);
    CHECK_FALSE(left.Due());
}

TEST_CASE("unstuck fall loop: a same-scene-only Beside never loads: an answer from another scene ends the trip") {
    const auto here = At("IceCavern", 0, 0, 0);
    Trip trip;
    auto a = trip.Start(2, "Saria", here, kS, true);
    REQUIRE(a.ask);
    a = trip.Accepted(2, Target("ZorasFountain", 5, 1, 6), here, 2 * kS);
    CHECK_FALSE(a.scene);
    CHECK_FALSE(a.move);
    CHECK(trip.phase() == Trip::Phase::idle);
    CHECK(Has(a.lines, "not moved there"));
    a = trip.Start(2, "Saria", here, 3 * kS, true);
    a = trip.Accepted(2, Target("IceCavern", 5, 1, 6), here, 4 * kS);
    REQUIRE(a.move);
    CHECK(a.move->x == 5);
    // A plain /teleport (not same scene only) still loads their scene
    a = trip.Start(2, "Saria", here, 5 * kS);
    a = trip.Accepted(2, Target("KakarikoVillage_Child", 10, 2, 20), here, 6 * kS);
    CHECK(a.scene);
}

TEST_CASE("unstuck fall loop: the chat line of its placing") {
    UnstuckPlan p;
    p.kind = UnstuckPlan::Kind::entrance;
    CHECK(CoopTeleport::FallDoneLine(p) == "unstuck: you kept falling: at the entrance");
    p.kind = UnstuckPlan::Kind::fight_arrival;
    CHECK(CoopTeleport::FallDoneLine(p) == "unstuck: you kept falling: at your spot in the boss room");
}

TEST_CASE("come back (design-join-load-place-0142 phase 3): the kept place, its age, a day, the dungeon entrance") {
    using CoopTeleport::ComeBackIn;
    using CoopTeleport::ComeBackNo;
    using CoopTeleport::ComeBackPlan;
    constexpr std::int64_t kNow = 1'800'000'000'000;
    const auto In = [](const char* scene, const char* start, float x, float y, float z) {
        ComeBackIn in;
        in.scene = scene;
        in.start = start;
        in.at = Vec{x, y, z};
        in.age = proto::Age::adult;
        in.written_ms = kNow - 60'000;
        in.now_ms = kNow;
        in.local.scene = "HyruleField";
        in.local.position = Vec{0, 0, 0};
        in.local.age = proto::Age::adult;
        return in;
    };
    const auto No = [](const ComeBackIn& in) -> std::optional<ComeBackNo> {
        const auto r = CoopTeleport::PlanComeBack(in);
        if (const auto* no = std::get_if<ComeBackNo>(&r)) return *no;
        return std::nullopt;
    };
    const auto Plan = [](const ComeBackIn& in) { return std::get<ComeBackPlan>(CoopTeleport::PlanComeBack(in)); };

    // another scene: the map change to the kept start point, then the place move to the kept place
    const ComeBackIn ok = In("DeathMountainCrater_Adult", "Crater_GoronCitySide", -50.0f, 121.0f, -18.0f);
    REQUIRE_FALSE(No(ok));
    CHECK(Plan(ok).map_change);
    CHECK(Plan(ok).start == "Crater_GoronCitySide");
    REQUIRE(Plan(ok).place);
    CHECK(Plan(ok).place->x == doctest::Approx(-50.0f));
    // a start the table lacks: the nearest one of that scene
    ComeBackIn in = ok;
    in.start = "-";
    CHECK(Plan(in).start == "Crater_GoronCitySide");
    // the fallback switch: the start point only
    in = ok;
    in.place_move = false;
    CHECK_FALSE(Plan(in).place);
    CHECK(Plan(in).map_change);
    // off
    in = ok;
    in.on = false;
    CHECK(No(in) == ComeBackNo::off);
    // a day: 24 h is used, a minute more is not; a record from a clock far ahead is not
    in = ok;
    in.written_ms = kNow - CoopTeleport::kComeBackMaxAgeMs;
    CHECK_FALSE(No(in));
    in.written_ms -= 60'000;
    CHECK(No(in) == ComeBackNo::old);
    in.written_ms = kNow + CoopTeleport::kComeBackClockSlackMs + 1;
    CHECK(No(in) == ComeBackNo::old);
    in.written_ms = 0;
    CHECK(No(in) == ComeBackNo::old);
    // the other age: kept as a child, or a place of the other age's scene
    in = ok;
    in.age = proto::Age::child;
    CHECK(No(in) == ComeBackNo::other_age);
    in = ok;
    in.local.age = proto::Age::child;
    in.age.reset();
    CHECK(No(in) == ComeBackNo::other_age);  // (DeathMountainCrater_Adult is an adult's scene)
    // a scene with no start point of ours, and a boss stage (never)
    in = ok;
    in.scene = "NoSuchScene";
    CHECK(No(in) == ComeBackNo::no_start);
    in = ok;
    in.scene = "BarinadeStage";
    in.start = "BarinadeStage";
    CHECK(No(in) == ComeBackNo::boss_stage);
    // a dungeon: its entrance start only (never a back door), no place move
    in = ok;
    in.scene = "IceCavern";
    in.start = "IceCavern_FromZoraFountain_Backdoor";
    in.at = Vec{-40.0f, 98.0f, 60.0f};
    CHECK(Plan(in).dungeon);
    CHECK(Plan(in).start == "IceCavern_FromZoraFountain");
    CHECK_FALSE(Plan(in).place);
    CHECK(Plan(in).map_change);
    in.local.scene = "IceCavern";  // the load put Link in that dungeon already
    CHECK(No(in) == ComeBackNo::here);
    CHECK(CoopTeleport::DungeonEntranceStart("SpiritTemple") == std::optional<std::string>("SpiritTemple_Entrance"));
    // the same scene: the place move alone, unless Link already stands there
    in = ok;
    in.local.scene = "DeathMountainCrater_Adult";
    in.local.position = Vec{0, 0, 0};
    REQUIRE_FALSE(No(in));
    CHECK_FALSE(Plan(in).map_change);
    CHECK(Plan(in).place);
    in.local.position = Vec{-49.0f, 121.0f, -18.0f};
    CHECK(No(in) == ComeBackNo::here);
    // design-darklink-black-after-win-0144: never back into a boss rematch stage (only the statue's flow enters one)
    in = ok;
    in.scene = "DarkLinkStage";
    in.start = "DarkLinkStage";
    in.age.reset();
    CHECK(No(in) == ComeBackNo::boss_stage);
    // fix-join-wrong-scene-0151: only into the host's scene; a place kept while the host has moved on is not used
    in = ok;
    in.host_scene = "DeathMountainCrater_Adult";
    REQUIRE_FALSE(No(in));
    CHECK(Plan(in).map_change);
    in.host_scene = "InsideTheDekuTree";  // the host plays elsewhere now (row: guest sent to the Forest Temple)
    CHECK(No(in) == ComeBackNo::host_elsewhere);
    CHECK(CoopTeleport::ComeBackReason(ComeBackNo::host_elsewhere) == "the host is in another scene now");
    in = ok;
    in.scene = "ForestTemple";
    in.start = "-";
    in.host_scene = "InsideTheDekuTree";
    CHECK(No(in) == ComeBackNo::host_elsewhere);
    in.host_scene = "ForestTemple";  // the host is in that dungeon: back to its entrance
    CHECK(Plan(in).dungeon);
}

TEST_CASE("teleport: no trip between a boss rematch stage and another scene (design-darklink-black-after-win-0144)") {
    // (e) the 25 stages + the interval room lend the rematch's gear; the museum and the world do not
    std::size_t lent = 0;
    for (const std::string_view s : CoopKillGate::HallScenes()) {
        if (CoopTeleport::LentGearScene(s)) ++lent;
    }
    CHECK(lent == 26);
    CHECK(CoopTeleport::LentGearScene("DarkLinkStage"));
    CHECK(CoopTeleport::LentGearScene("BossRushIntervalRoom"));
    CHECK_FALSE(CoopTeleport::LentGearScene("EnemyMuseum"));
    for (const char* s : {"HyruleField_Adult", "HyruleField_Child", "DekuTree", "WaterTemple", "SpiritTemple",
                          "GerudoTrainingGround", "IceCavern", ""}) {
        CHECK_FALSE(CoopTeleport::LentGearScene(s));
    }
    // (a) into one from the world: no scene, idle, the line
    {
        Trip trip;
        const Local here = At("HyruleField_Child", 0, 0, 0);
        trip.Start(2, "Saria", here, 0);
        const auto a = trip.Accepted(2, Target("DarkLinkStage", -77.9f, 125.5f, -75.8f), here, kS);
        CHECK_FALSE(a.scene);
        CHECK_FALSE(a.move);
        CHECK(trip.phase() == Trip::Phase::idle);
        CHECK(Has(a.lines, "teleport: Saria is in a boss rematch: start it yourself from the Dream World"));
    }
    // (b) out of one to the world: the same refusal, our line
    {
        Trip trip;
        const Local here = At("GohmaStage", 0, 0, 0);
        trip.Start(2, "Saria", here, 0);
        const auto a = trip.Accepted(2, Target("HyruleField_Child", 10, 0, 10), here, kS);
        CHECK_FALSE(a.scene);
        CHECK_FALSE(a.move);
        CHECK(trip.phase() == Trip::Phase::idle);
        CHECK(Has(a.lines, "teleport: not out of a boss rematch: win or leave it first"));
    }
    // (c) the same stage: a place move, no load
    {
        Trip trip;
        const Local here = At("DarkLinkStage", 0, 0, 0);
        trip.Start(2, "Saria", here, 0);
        const auto a = trip.Accepted(2, Target("DarkLinkStage", 5, 1, 6), here, kS);
        REQUIRE(a.move);
        CHECK(a.move->x == 5.0f);
        CHECK_FALSE(a.scene);
        CHECK(Has(a.lines, "next to Saria"));
    }
    // (d) the museum keeps the player's own gear: still a trip
    {
        Trip trip;
        const Local here = At("HyruleField_Child", 0, 0, 0);
        trip.Start(2, "Saria", here, 0);
        const auto a = trip.Accepted(2, Target("EnemyMuseum", 0, 0, 0), here, kS);
        REQUIRE(a.scene);
        CHECK(*a.scene == "EnemyMuseum");
        CHECK(trip.phase() == Trip::Phase::travelling);
    }
}

// rca-trial-start-warp-0144: a MapChange (the Trial of Courage's arena, the warp, HV's place) is held while our Link's
// actor is missing (a run file's load: the place is read ~90 frames before he stands), asked after the arrival event,
// asked again while the game does not take it, and dropped for good.
TEST_CASE("map ask: held with no Link, asked once after the arrival event, taken by the load") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    Local l = At("Kakariko", 1, 2, 3);   // the place, from the GameUI copy
    l.link = false;
    int asks = 0;
    for (int i = 0; i < 100; ++i) {   // 100 frames with no Link: none used up, never asked
        t += 16'667;
        if (a.Tick(l, true, t) == MapAsk::Act::ask) ++asks;
    }
    CHECK(asks == 0);
    CHECK(a.phase() == MapAsk::Phase::held);
    l.link = true;
    l.event = true;                     // the arrival event begins a few frames after Link appears
    for (int i = 0; i < 120; ++i) {
        t += 16'667;
        if (a.Tick(l, true, t) == MapAsk::Act::ask) ++asks;
    }
    CHECK(asks == 0);
    l.event = false;                    // free play
    t += 16'667;
    REQUIRE(a.Tick(l, true, t) == MapAsk::Act::ask);
    a.Asked(t);
    CHECK(a.asks() == 1);
    l.event = true;                     // our map change event runs
    for (int i = 0; i < 300; ++i) {
        t += 16'667;
        CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
    }
    l.event = false;
    l.reserved_banc = std::string("BarinadeStage");   // its end reserves our scene
    t += 16'667;
    CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
    CHECK(a.phase() == MapAsk::Phase::taken);
    CHECK_FALSE(a.active());
}

TEST_CASE("map ask: not taken, asked again three times in all, then failed with its reason") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    Local l = At("Kakariko", 1, 2, 3);
    l.link = true;
    int asks = 0;
    MapAsk::Act last = MapAsk::Act::none;
    for (int i = 0; i < 2000 && last != MapAsk::Act::failed; ++i) {   // the game refuses it (Link in the air)
        t += 16'667;
        last = a.Tick(l, true, t);
        if (last == MapAsk::Act::ask) {
            ++asks;
            a.Asked(t);
        }
    }
    CHECK(asks == MapAsk::kMaxAsks);
    CHECK(last == MapAsk::Act::failed);
    CHECK(a.phase() == MapAsk::Phase::failed);
    CHECK(a.why() == "not taken after 3 asks");
}

TEST_CASE("map ask: Link gone or a load after the ask (its reservation missed): taken, never asked into the next scene") {
    using CoopTeleport::MapAsk;
    for (const bool load : {false, true}) {
        for (const bool again : {false, true}) {   // (again: held for its next ask when Link goes)
            MapAsk a;
            std::uint64_t t = 10 * kS;
            a.Want("BarinadeStage", "BarinadeStage", false, t);
            Local l = At("Kakariko", 1, 2, 3);
            l.link = true;
            REQUIRE(a.Tick(l, true, t) == MapAsk::Act::ask);
            a.Asked(t);
            if (again) {
                t += MapAsk::kAgainUs;
                REQUIRE(a.Tick(l, true, t) == MapAsk::Act::again);
            }
            t += 16'667;
            CHECK(a.Tick(load ? [&] { Local b = l; b.loading_banc = true; return b; }() : Local{}, true, t) == MapAsk::Act::none);
            CHECK(a.phase() == MapAsk::Phase::taken);
            for (int i = 0; i < 600; ++i) {   // the next scene, or another file: Link stands free
                t += 16'667;
                CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
            }
        }
    }
}

TEST_CASE("map ask: dropped (the run ended or went home) is never asked, every hold has its cap") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    Local l = At("Kakariko", 1, 2, 3);
    l.link = false;
    t += kS;
    CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
    a.Drop();
    CHECK_FALSE(a.active());
    l.link = true;
    for (int i = 0; i < 600; ++i) {
        t += 16'667;
        CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
    }
    // No Link for ever: failed after kHoldUs, with the reason.
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    l.link = false;
    MapAsk::Act last = MapAsk::Act::none;
    const std::uint64_t t0 = t;
    while (last == MapAsk::Act::none && t - t0 < 2 * MapAsk::kHoldUs) {
        t += 16'667;
        last = a.Tick(l, true, t);
    }
    CHECK(last == MapAsk::Act::failed);
    CHECK(t - t0 >= MapAsk::kHoldUs);
    CHECK(a.why() == "no free frame in 60 s (our Link's actor is missing)");
    // An event for ever: kBusyFrames frames.
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    l.link = true;
    l.event = true;
    int frames = 0;
    last = MapAsk::Act::none;
    while (last == MapAsk::Act::none && frames < 1000) {
        t += 16'667;
        ++frames;
        last = a.Tick(l, true, t);
    }
    CHECK(last == MapAsk::Act::failed);
    CHECK(frames == MapAsk::kBusyFrames);
    CHECK(a.why() == "no free frame for 5 s (an event runs)");
    // A load: held, nothing used up; its end with Link: asked.
    a.Want("BarinadeStage", "BarinadeStage", true, t);
    CHECK(a.retry());
    l.event = false;
    l.loading_banc = true;
    for (int i = 0; i < 1000; ++i) {
        t += 16'667;
        CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
    }
    l.loading_banc = false;
    t += 16'667;
    CHECK(a.Tick(l, true, t) == MapAsk::Act::ask);
}

TEST_CASE("come back: a guest kept in the Forest Temple is not sent there while the host is in the Deku Tree (fix-join-wrong-scene-0151)") {
    CoopTeleport::ComeBackIn in;
    in.scene = "ForestTemple";  // the place kept in the session before (row: Velvet's 13:31 session)
    in.start = "-";
    in.at = Vec{0, 0, 0};
    in.age = proto::Age::adult;
    in.written_ms = 1'800'000'000'000 - 20 * 60'000;  // 20 min ago: within the day
    in.now_ms = 1'800'000'000'000;
    in.local.scene = "HyruleField";  // where the host's game put us
    in.local.position = Vec{0, 0, 0};
    in.local.age = proto::Age::adult;
    in.host_scene = "InsideTheDekuTree";  // HOSTLINE
    const auto r = CoopTeleport::PlanComeBack(in);
    const auto* plan = std::get_if<CoopTeleport::ComeBackPlan>(&r);
    CHECK_FALSE((plan != nullptr && plan->map_change && plan->scene == "ForestTemple"));
}

// fix-mapchange-refused-0152 (rows 2299 2104 2202 2206 2208 2217 2271): the game's event manager refuses every other
// event while it waits for one, and the starter's own gate.
TEST_CASE("map ask refusal: the next ask is the one the manager's state lets through") {
    using CoopTeleport::AskForm;
    using CoopTeleport::NextAskForm;
    using CoopTeleport::Refusal;
    const std::vector<std::string> ours{"Dm_DodongoCave_BossOut", "Dm_Arrive_Entrance"};
    Refusal r;
    CHECK(NextAskForm(r, ours) == AskForm::map_change);  // nothing read: as before
    r.read = true;
    CHECK(NextAskForm(r, ours) == AskForm::map_change);  // no gate seen: as before
    r.pending = "Dm_DodongoCave_BossOut";                // the black picture: our arrival, reserved, never begun
    CHECK(NextAskForm(r, ours) == AskForm::pending_event);
    r.starter_gate = true;                               // (asked by name with no starter: the starter gate is not in its way)
    CHECK(NextAskForm(r, ours) == AskForm::pending_event);
    r.running = true;                                    // it began after all: nothing of ours into a running event
    CHECK(NextAskForm(r, ours) == AskForm::map_change);
    r.running = false;
    r.pending = "Dm_Boss_Appear";                        // an event that is not ours: the game's to begin, never asked by us
    CHECK(NextAskForm(r, ours) == AskForm::map_change);
    CHECK(NextAskForm(r, {}) == AskForm::map_change);
    r.pending.clear();                                   // only our Link's actor in the way: the same ask with no starter
    CHECK(NextAskForm(r, ours) == AskForm::no_link);
    r.flags = 1u << 11;                                  // every request answers 0: no other form helps
    CHECK(NextAskForm(r, ours) == AskForm::map_change);
    r.flags = 1u;
    r.pending = "Dm_DodongoCave_BossOut";
    CHECK(NextAskForm(r, ours) == AskForm::map_change);
}

TEST_CASE("map ask refusal: the warning names what the manager showed") {
    using CoopTeleport::Refusal;
    using CoopTeleport::RefusalText;
    CHECK(RefusalText(Refusal{}).empty());
    Refusal r;
    r.read = true;
    r.flags = 0x4000;
    CHECK(RefusalText(r) == "no gate of its event manager seen (manager flags 0x4000)");
    r.pending = "Dm_DodongoCave_BossOut";
    r.starter_gate = true;
    const std::string text = RefusalText(r);
    CHECK(text.find("waits for the event Dm_DodongoCave_BossOut, which has not begun") != std::string::npos);
    CHECK(text.find("our Link's actor starts no event now") != std::string::npos);
    r.flags = 0x800;
    CHECK(RefusalText(r).find("takes no event now") != std::string::npos);
    CHECK(RefusalText(r).find("switched off") == std::string::npos);
    r.flags = 0x8;
    CHECK(RefusalText(r).find("its main events are switched off") != std::string::npos);
    CHECK_FALSE(r.AllRefused());
}

TEST_CASE("map ask refusal: the starter's gate is bit 16 of +0x30 or the low two bits of +0x4ac") {
    using CoopTeleport::StarterGate;
    CHECK_FALSE(StarterGate(0, 0));
    CHECK_FALSE(StarterGate(0xfffeffffu, 0xfffffffcu));
    CHECK(StarterGate(1u << 16, 0));
    CHECK(StarterGate(0, 1));
    CHECK(StarterGate(0, 2));
}

TEST_CASE("map ask refusal: the arrival the game waits for is asked once, beside the three map change asks") {
    using CoopTeleport::AskForm;
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("DodongoCavern", "Entrance", false, t);
    Local l = At("DodongoCavern", 1, 2, 3);
    l.link = true;
    std::vector<AskForm> forms;
    MapAsk::Act last = MapAsk::Act::none;
    for (int i = 0; i < 4000 && last != MapAsk::Act::failed; ++i) {   // the manager waits for our arrival every time
        t += 16'667;
        last = a.Tick(l, true, t);
        if (last == MapAsk::Act::ask) {
            forms.push_back(a.form());
            if (a.form() == AskForm::pending_event) {
                CHECK(a.pending() == "Dm_DodongoCave_BossOut");
            }
            a.Asked(t);
            CHECK(a.form() == AskForm::map_change);
            CHECK(a.pending().empty());
        } else if (last == MapAsk::Act::again) {
            a.Refused(AskForm::pending_event, "Dm_DodongoCave_BossOut");
        }
    }
    // The first refusal's next ask is the arrival event, not counted; a second pending ask counts as any other.
    REQUIRE(forms.size() == 4);
    CHECK(forms[0] == AskForm::map_change);
    CHECK(forms[1] == AskForm::pending_event);
    CHECK(forms[2] == AskForm::pending_event);
    CHECK(forms[3] == AskForm::pending_event);
    CHECK(last == MapAsk::Act::failed);
    CHECK(a.why() == "not taken after 3 asks");

    // The arrival begins after the pending ask (an event runs): the map change is asked after it, as a plain one.
    MapAsk b;
    t = 10 * kS;
    b.Want("DodongoCavern", "Entrance", false, t);
    REQUIRE(b.Tick(l, true, t) == MapAsk::Act::ask);
    b.Asked(t);
    t += MapAsk::kAgainUs;
    REQUIRE(b.Tick(l, true, t) == MapAsk::Act::again);
    b.Refused(AskForm::pending_event, "Dm_DodongoCave_BossOut");
    REQUIRE(b.Tick(l, true, t) == MapAsk::Act::ask);
    CHECK(b.form() == AskForm::pending_event);
    b.Asked(t);
    CHECK(b.asks() == 1);
    Local ev = l;
    ev.event = true;
    for (int i = 0; i < 300; ++i) {
        t += 16'667;
        CHECK(b.Tick(ev, true, t) == MapAsk::Act::none);
    }
    t += MapAsk::kAgainUs;
    REQUIRE(b.Tick(l, true, t) == MapAsk::Act::again);
    // (an event ran since the ask: whatever the refusal showed is out of date, the arrival is never asked twice)
    b.Refused(AskForm::pending_event, "Dm_DodongoCave_BossOut");
    REQUIRE(b.Tick(l, true, t) == MapAsk::Act::ask);
    CHECK(b.form() == AskForm::map_change);
    b.Asked(t);
    CHECK(b.asks() == 2);
    // A pending form with no name is the same ask; a new Want forgets the form.
    b.Want("DodongoCavern", "Entrance", false, t);
    b.Refused(AskForm::pending_event, "");
    CHECK(b.form() == AskForm::map_change);
    b.Refused(AskForm::no_link);
    CHECK(b.form() == AskForm::no_link);
    b.Want("DodongoCavern", "Entrance", true, t);
    CHECK(b.form() == AskForm::map_change);
}

// ---- fix-trial-age-pick-black-screen-0152: the party's pause and an area load of ours ----
TEST_CASE("map ask: the party's pause holds the world: nothing is asked nor counted until it lets go") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    Local l = At("BarinadeStage", 1, 2, 3);
    l.link = true;
    l.world_held = true;
    bool none = true;
    for (int i = 0; i < 60 * 120; ++i) {   // two minutes: past every cap
        t += 16'667;
        none = none && a.Tick(l, true, t) == MapAsk::Act::none;
    }
    CHECK(none);
    CHECK(a.phase() == MapAsk::Phase::held);
    l.world_held = false;
    t += 16'667;
    REQUIRE(a.Tick(l, true, t) == MapAsk::Act::ask);
    a.Asked(t);
    l.world_held = true;                   // a pause that slipped in behind the ask: not a refusal
    for (int i = 0; i < 60 * 30; ++i) {
        t += 16'667;
        none = none && a.Tick(l, true, t) == MapAsk::Act::none;
    }
    CHECK(none);
    CHECK(a.phase() == MapAsk::Phase::asked);
    CHECK(a.asks() == 1);
}

// A357: a game menu left open for longer than kBusyFrames dropped the ask (the Trial's arena, a carried player's map
// change): it waits for the menu to shut, as /teleport does, at most Trip::kMenuWaitUs a stretch.
TEST_CASE("map ask: a game menu left open holds the ask until it shuts, before and after the ask") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    Local l = At("Kakariko", 1, 2, 3);
    l.link = true;
    bool none = true;
    const auto run = [&](int seconds) {
        for (int i = 0; i < 60 * seconds; ++i) {
            t += 16'667;
            none = none && a.Tick(l, true, t) == MapAsk::Act::none;
        }
    };
    a.WantRelayed("BarinadeStage", "BarinadeStage", "Kakariko", t);
    l.menu = true;
    run(120);
    CHECK(none);
    CHECK(a.phase() == MapAsk::Phase::held);
    // The menu's time is not the hold's either: a frame in another player's hands after it does not end the ask.
    l.menu = false;
    l.in_hands = true;
    run(1);
    CHECK(none);
    CHECK(a.phase() == MapAsk::Phase::held);
    l.in_hands = false;
    t += 16'667;
    REQUIRE(a.Tick(l, true, t) == MapAsk::Act::ask);
    a.Asked(t);
    // A menu that opened just as we asked: not a refusal, no ask used up under it.
    l.menu = true;
    run(60);
    CHECK(none);
    CHECK(a.phase() == MapAsk::Phase::asked);
    CHECK(a.asks() == 1);
    l.menu = false;
    MapAsk::Act act = MapAsk::Act::none;
    const std::uint64_t shut = t;
    while (act == MapAsk::Act::none && t - shut < 10 * kS) {
        t += 16'667;
        act = a.Tick(l, true, t);
    }
    CHECK(act == MapAsk::Act::again);
}

TEST_CASE("map ask: a menu reading stuck at true ends the ask after the menu wait") {
    using CoopTeleport::MapAsk;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    const std::uint64_t t0 = t;
    Local l = At("Kakariko", 1, 2, 3);
    l.link = true;
    l.menu = true;
    a.Want("BarinadeStage", "BarinadeStage", false, t);
    MapAsk::Act act = MapAsk::Act::none;
    while (act == MapAsk::Act::none && t - t0 < 2 * CoopTeleport::Trip::kMenuWaitUs) {
        t += 16'667;
        act = a.Tick(l, true, t);
    }
    CHECK(act == MapAsk::Act::failed);
    CHECK(t - t0 >= CoopTeleport::Trip::kMenuWaitUs);
    CHECK(a.why() == "no free frame for 5 s (a game menu is in front)");
}

TEST_CASE("load under way: from the ask to the arrival event's end, a stray reservation of the game's for 30 s at most") {
    CoopTeleport::LoadUnderway u;
    std::uint64_t t = 10 * kS;
    Local l = At("BarinadeStage", 1, 2, 3);
    CHECK_FALSE(u.Tick(false, l, t));
    CHECK(u.Tick(true, l, t));             // our ask, starter or arrival watch
    l.event = true;                        // an event that reserves nothing (a talk): no load
    CHECK_FALSE(u.Tick(false, l, t));
    l.reserved_banc = std::string("BarinadeStage");
    CHECK(u.Tick(false, l, t));            // the arrival event: the reservation still stands
    l.event = false;
    CHECK_FALSE(u.Tick(false, l, t));      // over; a reservation left of the scene we are in is no load
    l.reserved_banc = std::string("Kakariko");
    CHECK(u.Tick(false, l, t));
    CHECK(u.Tick(false, l, t + CoopTeleport::LoadUnderway::kGameMostUs - 1));
    CHECK_FALSE(u.Tick(false, l, t + CoopTeleport::LoadUnderway::kGameMostUs));
    CHECK(u.Tick(true, l, t + CoopTeleport::LoadUnderway::kGameMostUs));
}

TEST_CASE("Adult Link taken with another pick owed, or while another player still chooses: the arena loads and arrives") {
    // A boss stage's arena (no entrance actor): the arrival begins only when ArrivalStarter empties the starter. The
    // game stands still while the pause holds it, our clocks run on (live-r2-1347: black for good).
    namespace pk = CoopRoguePick;
    for (const std::uint64_t asked_at_ms : {0ull, 20'000ull}) {   // asked at once (the race), or once the pause is off
        pk::PartyPause party;
        CoopTeleport::ArrivalStarter starter;
        CoopTeleport::LoadUnderway load;
        CoopTeleport::MapAsk ask;
        std::uint64_t t = 10 * kS;
        const std::uint64_t t0 = t;
        ask.Want("BarinadeStage", "BarinadeStage", false, t);
        Local l = At("BarinadeStage", 1, 2, 3);
        l.link = true;
        bool held = asked_at_ms != 0, underway = false, arrived = false;
        int fade = 0, loading = 0;
        std::string at;
        for (; t - t0 < 90 * kS && !arrived; t += 33'333) {
            const std::uint64_t ms = (t - t0) / 1000;
            const bool choosing = ms < 20'000 || ms > 40'000;   // somebody's page is up for 20 s, and again later
            l.world_held = held;
            if (ask.Tick(l, true, t) == CoopTeleport::MapAsk::Act::ask) {
                CHECK_FALSE(held);
                ask.Asked(t);
                starter.Begin(l.scene.value(), "BarinadeStage", t);
                fade = 1;
            }
            if (!held && fade > 0 && ++fade == 45) {            // the game's event, its fade, its load
                l.reserved_banc = std::string("BarinadeStage");
                at = "BarinadeStage";
                loading = 60;
                fade = 0;
            }
            if (loading > 0) --loading;
            l.loading_banc = loading > 0;
            if (starter.Tick(l.reserved_banc, at, l.loading_banc, t)) at.clear();
            arrived = l.reserved_banc.has_value() && !l.loading_banc && at.empty();
            underway = load.Tick(ask.phase() == CoopTeleport::MapAsk::Phase::asked || starter.active(), l, t);
            held = pk::HoldsWorld(party, true, l.loading_banc, underway, false, choosing, ms);
        }
        CHECK(arrived);
        CHECK(starter.writes() > 0);
    }
}

// warp-held-softlock: the map change event asked while another player's Lifter holds our Link never ended (black).
TEST_CASE("map ask: in another player's hands held, the lift let go, asked once our Link stands") {
    using namespace CoopTeleport;
    MapAsk a;
    HandsGate hands;
    std::uint64_t t = 10 * kS, steps = 1;
    a.Want("StalfosStage", "StalfosStage", false, t);
    Local l = At("Kakariko", 1, 2, 3);
    l.link = true;
    for (int i = 0; i < 600; ++i) {   // longer than kBusyFrames: the hold uses no ask and no busy frame up
        t += 16'667;
        l.in_hands = hands.Tick(true, GameHold{true, ++steps}, t);
        CHECK(a.Tick(l, true, t) == MapAsk::Act::none);
        CHECK(LetGoWanted(l, a.phase() == MapAsk::Phase::held, false));
    }
    const std::uint64_t out = t;      // let go: it falls and lands first
    MapAsk::Act act = MapAsk::Act::none;
    while (act == MapAsk::Act::none && t < out + 5 * kS) {
        t += 16'667;
        l.in_hands = hands.Tick(false, GameHold{false, ++steps}, t);
        act = a.Tick(l, true, t);
    }
    CHECK(act == MapAsk::Act::ask);
    CHECK(t - out >= HandsGate::kStandUs);
    CHECK(t - out < HandsGate::kStandUs + kS / 10);
    CHECK_FALSE(LetGoWanted(l, true, false));
}

TEST_CASE("map ask: hands that never let go: given up with the reason, never asked in them") {
    using namespace CoopTeleport;
    MapAsk a;
    std::uint64_t t = 10 * kS;
    a.Want("StalfosStage", "StalfosStage", false, t);
    Local l = At("Kakariko", 1, 2, 3);
    l.link = true;
    l.in_hands = true;
    CHECK(a.Tick(l, true, t + MapAsk::kHoldUs - 1) == MapAsk::Act::none);
    CHECK(a.Tick(l, true, t + MapAsk::kHoldUs) == MapAsk::Act::failed);
    CHECK(a.why().find("another player's hands") != std::string::npos);
}

TEST_CASE("hands gate: our lift is over, but the game has not let go yet (review of warp-held-softlock)") {
    using namespace CoopTeleport;
    std::uint64_t t = 10 * kS;
    {   // The main thread stands still after the lift's end: no step, no drop, however long.
        HandsGate h;
        CHECK(h.Tick(true, GameHold{true, 100}, t));
        for (int i = 0; i < 300; ++i) CHECK(h.Tick(false, GameHold{false, 100}, t += 16'667));
        for (std::uint64_t s = 101; s < 100 + HandsGate::kStandSteps; ++s) CHECK(h.Tick(false, GameHold{false, s}, ++t));
        CHECK_FALSE(h.Tick(false, GameHold{false, 100 + HandsGate::kStandSteps}, ++t));
    }
    {   // A Lifter that never lets go: in the hands for as long; the copy gone: the stand time from there.
        HandsGate h;
        std::uint64_t s = 1;
        CHECK(h.Tick(true, GameHold{true, s}, t));
        for (int i = 0; i < 600; ++i) CHECK(h.Tick(false, GameHold{true, ++s}, t += 16'667));
        const std::uint64_t gone = t;
        while (h.Tick(false, GameHold{false, ++s}, t += 16'667)) REQUIRE(t < gone + 5 * kS);
        CHECK(t - gone >= HandsGate::kStandUs);
    }
    for (const std::optional<GameHold>& none : {std::optional<GameHold>{}, std::optional<GameHold>{GameHold{}}}) {
        HandsGate h;   // no session, or nothing reads the game: the stand time alone
        CHECK_FALSE(h.Tick(false, none, t));
        CHECK(h.Tick(true, none, t));
        CHECK(h.Tick(false, none, t + HandsGate::kStandUs - 1));
        CHECK_FALSE(h.Tick(false, none, t + HandsGate::kStandUs));
    }
}

TEST_CASE("let go: only for a map change that could be asked now") {
    using namespace CoopTeleport;
    Local l = At("Kakariko", 1, 2, 3);
    CHECK_FALSE(LetGoWanted(l, true, true));   // no hands
    l.in_hands = true;
    CHECK_FALSE(LetGoWanted(l, false, false));
    CHECK(LetGoWanted(l, true, false));
    CHECK(LetGoWanted(l, false, true));
    for (bool Local::* busy : {&Local::event, &Local::menu, &Local::loading_banc, &Local::world_held}) {
        Local b = l;
        b.*busy = true;
        CHECK_FALSE(LetGoWanted(b, true, true));
    }
}

TEST_CASE("teleport: in another player's hands the map change event is asked once they are empty") {
    Trip trip(true);
    Local held = At("KakarikoVillage_Child", 0, 0, 0);
    held.in_hands = true;
    trip.Start(2, "Saria", held, 0);
    auto a = trip.Accepted(2, Target("Graveyard_Child", -35, 98, 8), held, kS);
    REQUIRE(a.scene);
    CHECK_FALSE(a.start_event);
    for (std::uint64_t t = kS + kS / 2; t < 6 * kS; t += kS / 2) {
        CHECK_FALSE(trip.Tick(held, t).start_event);
    }
    Local free = held;
    free.in_hands = false;
    CHECK(trip.Tick(free, 6 * kS).start_event);
    CHECK_FALSE(trip.Tick(free, 6 * kS + kS / 2).start_event);
}

// carried-warp-269: the game's own teleport while another player held our Link: black for ever.
TEST_CASE("held: the game's own events are refused in the hands, only a map change until our Link stands") {
    using namespace CoopTeleport;
    CHECK(HeldRefuses(HeldNow::hands, kMapChangeEvent));
    CHECK(HeldRefuses(HeldNow::hands, "Demo_Story"));
    CHECK(HeldRefuses(HeldNow::landing, kMapChangeEvent));
    CHECK_FALSE(HeldRefuses(HeldNow::landing, "DmF_SY_FallDown"));   // thrown into a pit: the game's void-out
    CHECK_FALSE(HeldRefuses(HeldNow::free, kMapChangeEvent));
    CHECK(AskerRepeats("DmF_SY_FallDown"));
    CHECK_FALSE(AskerRepeats("Demo_Story"));
}

TEST_CASE("held: the game's map change is relayed once, and dropped when the game changes the map itself") {
    using namespace CoopTeleport;
    const std::uint64_t t = 10 * kS;
    Local l = At("HyruleField_Adult", 1, 2, 3);
    l.link = true;
    l.in_hands = true;
    MapAsk a;
    a.WantRelayed("KokiriForest_Adult", "Start", "HyruleField_Adult", t);
    CHECK(a.Tick(l, true, t + 1) == MapAsk::Act::none);
    CHECK(LetGoWanted(l, a.phase() == MapAsk::Phase::held, false));
    l.in_hands = false;
    CHECK(a.Tick(l, true, t + 2) == MapAsk::Act::ask);
    for (int i = 0; i < 4; ++i) {
        MapAsk b;
        b.WantRelayed("KokiriForest_Adult", "Start", "HyruleField_Adult", t);
        Local g = l;
        if (i == 0) g.loading_banc = true;
        if (i == 1) g.load_pending = true;
        if (i == 2) g.reserved_banc = "KokiriForest_Adult";
        if (i == 3) g.scene = "KokiriForest_Adult";
        CHECK(b.Tick(g, true, t + 1) == MapAsk::Act::overtaken);
        CHECK_FALSE(b.active());
        CHECK_FALSE(b.why().empty());
    }
    MapAsk own;   // our own ask still waits for a load to end
    own.Want("KokiriForest_Adult", "Start", false, t);
    l.loading_banc = true;
    CHECK(own.Tick(l, true, t + 1) == MapAsk::Act::none);
    CHECK(own.active());
}

TEST_CASE("held: another event is asked again once our Link stands, else dropped with a reason") {
    using namespace CoopTeleport;
    Local l = At("HyruleField_Adult", 1, 2, 3);
    l.link = true;
    l.in_hands = true;
    HeldAsk ask;
    ask.name = "Demo_Story";
    ask.args.push_back({"Who", "Saria", false});
    ask.starter = 0x1234;
    HeldAsks h;
    CHECK(h.Keep(ask, "HyruleField_Adult", kS));
    CHECK_FALSE(h.Keep(ask, "HyruleField_Adult", kS));   // its asker asks every frame
    CHECK_FALSE(h.Tick(l, false, 2 * kS).ask);
    l.in_hands = false;
    CHECK_FALSE(h.Tick(l, true, 2 * kS).ask);            // a map change goes first
    const auto act = h.Tick(l, false, 2 * kS);
    REQUIRE(act.ask);
    CHECK(act.ask->starter == 0x1234);
    REQUIRE(act.ask->Find("Who") != nullptr);
    CHECK(*act.ask->Find("Who")->text == "Saria");
    CHECK(h.empty());

    CHECK(h.Keep(ask, "HyruleField_Adult", kS));         // its asker asked again and was heard
    CHECK(h.Taken("Demo_Story"));
    CHECK(h.empty());
    CHECK(h.Keep(ask, "KakarikoVillage_Adult", kS));     // another map now
    CHECK(h.Tick(l, false, 2 * kS).dropped.size() == 1);
    CHECK(h.Keep(ask, "HyruleField_Adult", kS));
    l.event = true;
    CHECK(h.Tick(l, false, kS + HeldAsks::kMostUs - 1).dropped.empty());
    CHECK(h.Tick(l, false, kS + HeldAsks::kMostUs).dropped.size() == 1);
}

TEST_CASE("held: an event kept after the frame read its time, or under a held world or a menu, is not dropped") {
    using namespace CoopTeleport;
    Local l = At("HyruleField_Adult", 1, 2, 3);
    l.link = true;
    l.in_hands = true;
    HeldAsk ask;
    ask.name = "Demo_Story";
    HeldAsks h;
    CHECK(h.Keep(ask, "HyruleField_Adult", kS + 1));   // the game's thread, between the frame's clock and its Tick
    CHECK(h.Tick(l, false, kS).dropped.empty());
    CHECK_FALSE(h.empty());
    l.world_held = true;
    CHECK(h.Tick(l, false, 3 * HeldAsks::kMostUs).dropped.empty());
    l.world_held = false;
    l.menu = true;
    CHECK(h.Tick(l, false, 6 * HeldAsks::kMostUs).dropped.empty());
    l.menu = false;
    l.in_hands = false;
    CHECK(h.Tick(l, false, 6 * HeldAsks::kMostUs + 1).ask);
}

TEST_CASE("held: every refused event lets the lift go, kept or not, until our Link is out of the hands") {
    using namespace CoopTeleport;
    Local l = At("HyruleField_Adult", 1, 2, 3);
    l.link = true;
    l.in_hands = true;
    HeldAsks h;
    CHECK_FALSE(h.LetGo());
    h.Refused();   // not kept: not all of it was read, no room, or its asker repeats it
    CHECK(h.empty());
    CHECK(h.LetGo());
    h.Tick(l, false, kS);
    CHECK(h.LetGo());
    CHECK(LetGoWanted(l, h.LetGo(), false));
    l.in_hands = false;
    h.Tick(l, false, 2 * kS);
    CHECK_FALSE(h.LetGo());   // a later lift is not ended for it
}
