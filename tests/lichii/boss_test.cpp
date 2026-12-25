// Tests for boss rooms together (lichii/hook/coop_boss.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "coop_boss.h"
#include "coop_boss_beaten.h"
#include "coop_live_events.h"

namespace proto = coop::protocol;
using CoopBoss::Actions;
using CoopBoss::Local;
using CoopBoss::Sync;
using CoopBoss::Vec;

namespace {

constexpr std::uint64_t kS = 1'000'000;

const CoopBoss::Room& Forest() {
    return *CoopBoss::RoomOfScene("ForestTemple");
}

Local At(const char* scene, Vec p, bool event = false, std::uint8_t self = 1) {
    Local l;
    l.scene = scene;
    l.position = p;
    l.event = event;
    l.self = self;
    l.boss_made = true;  // our game has made the boss (row 361's gate on the pull has its own cases)
    return l;
}

// A place in the Forest Temple outside the boss room (its entrance).
constexpr Vec kForestEntrance{0.0f, 101.5f, 78.4f};

// Player 2 at the Forest Temple's entrance, not movable (swimming, in a menu: Local::movable false).
Local Held() {
    Local l = At("ForestTemple", kForestEntrance, false, 2);
    l.movable = false;
    return l;
}
std::vector<proto::BossState> States(const Actions& a) {
    std::vector<proto::BossState> out;
    for (const auto& m : a.send) {
        out.push_back(m.state);
    }
    return out;
}

bool Has(const Actions& a, proto::BossState s) {
    const auto v = States(a);
    return std::find(v.begin(), v.end(), s) != v.end();
}

proto::BossRoom From(std::uint8_t player, const CoopBoss::Room& room, proto::BossState state) {
    return {player, std::string(room.scene), room.index, state};
}

} // namespace

TEST_CASE("boss: the eight rooms") {
    const auto rooms = CoopBoss::Rooms();
    REQUIRE(rooms.size() == 8);
    std::set<std::string_view> scenes;
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        const auto& r = rooms[i];
        CHECK(r.index == i);
        CHECK(r.index <= proto::kMaxBossRoom);
        scenes.insert(r.scene);
        CHECK(CoopBoss::RoomOfScene(r.scene) == &r);
        CHECK(CoopBoss::RoomByIndex(r.index) == &r);
        // The arrival point and every player's spot around it are in the room.
        CHECK(CoopBoss::Inside(r, r.arrive));
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
            CHECK(CoopBoss::Inside(r, CoopBoss::ArrivalFor(r, n)));
        }
        // All 16 spots differ, at least a unit apart.
        for (std::uint8_t a = 1; a <= proto::kMaxPlayers; ++a) {
            for (std::uint8_t b = a + 1; b <= proto::kMaxPlayers; ++b) {
                const Vec pa = CoopBoss::ArrivalFor(r, a);
                const Vec pb = CoopBoss::ArrivalFor(r, b);
                CHECK(std::hypot(pa.x - pb.x, pa.z - pb.z) > 1.0f);
            }
        }
        CHECK_FALSE(r.parts.empty());
        CHECK(r.parts[0] == r.boss);
        CHECK(r.intro.ends_with("_BossIn"));
        CHECK(r.outro.ends_with("_BossOut"));
    }
    CHECK(scenes.size() == 8);
    CHECK(rooms[0].era == CoopBoss::Era::child);
    CHECK(rooms[2].era == CoopBoss::Era::child);
    CHECK(rooms[3].era == CoopBoss::Era::adult);
    CHECK(CoopBoss::RoomByIndex(8) == nullptr);
    CHECK(CoopBoss::RoomOfScene("KokiriForest_Child") == nullptr);
}

TEST_CASE("boss: in the room or not") {
    CHECK(CoopBoss::RoomAt("ForestTemple", Forest().arrive) == &Forest());
    CHECK(CoopBoss::RoomAt("ForestTemple", kForestEntrance) == nullptr);
    CHECK(CoopBoss::RoomAt("WaterTemple", Forest().arrive) == nullptr);
    // Right place on the ground, wrong floor.
    Vec above = Forest().arrive;
    above.y += 40.0f;
    CHECK_FALSE(CoopBoss::Inside(Forest(), above));
    // The Shadow Temple's StartPos just before the boss room (above it).
    CHECK(CoopBoss::RoomAt("ShadowTemple", Vec{-138.5f, 42.0f, 21.2f}) == nullptr);
    CHECK_FALSE(CoopBoss::Inside(Forest(), Vec{NAN, 80.0f, -62.0f}));
    // Spot spread: two players never on the same point.
    CHECK(std::abs(CoopBoss::ArrivalFor(Forest(), 2).x - CoopBoss::ArrivalFor(Forest(), 4).x) > 2.0f);
    CHECK(std::abs(CoopBoss::ArrivalFor(Forest(), 1).z - CoopBoss::ArrivalFor(Forest(), 3).z) > 2.0f);
}

TEST_CASE("boss: entering sends in_room at once and every 2 s, leaving sends left") {
    Sync s;
    auto a = s.Tick(At("ForestTemple", kForestEntrance), 1 * kS);
    CHECK(a.send.empty());
    a = s.Tick(At("ForestTemple", Forest().arrive), 2 * kS);
    REQUIRE(a.send.size() == 1);
    CHECK(a.send[0].state == proto::BossState::in_room);
    CHECK(a.send[0].scene == "ForestTemple");
    CHECK(a.send[0].room == Forest().index);
    CHECK(a.send[0].player_number == 0);
    CHECK(s.phase() == Sync::Phase::waiting);
    CHECK(s.Tick(At("ForestTemple", Forest().arrive), 3 * kS).send.empty());
    a = s.Tick(At("ForestTemple", Forest().arrive), 4 * kS);
    CHECK(States(a) == std::vector{proto::BossState::in_room});
    a = s.Tick(At("ForestTemple", kForestEntrance), 5 * kS);
    CHECK(States(a) == std::vector{proto::BossState::left});
    CHECK(s.phase() == Sync::Phase::none);
}

TEST_CASE("boss: intro, fight and the boss's death") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    auto a = s.Tick(At("ForestTemple", Forest().arrive, true), 2 * kS);
    CHECK_FALSE(Has(a, proto::BossState::intro_start));  // no shut-in flag here: past the door at its end
    CHECK(s.phase() == Sync::Phase::intro);
    a = s.Tick(At("ForestTemple", Forest().arrive, false), 20 * kS);
    CHECK(Has(a, proto::BossState::intro_end));
    CHECK(s.phase() == Sync::Phase::fight);
    // The boss is never read here (no object walk): decided once the event is over and we are still in the room
    // (a scene change unloads a boss too: row 149, review of 0cda04cf).
    a = s.Tick(At("ForestTemple", Forest().arrive, true), 60 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::outro);
    s.Tick(At("ForestTemple", Forest().arrive, true), 70 * kS);
    a = s.Tick(At("ForestTemple", Forest().arrive, false), 80 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    a = s.Tick(At("ForestTemple", Forest().arrive, false), 82 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::done);
    // No heartbeat after the boss is beaten.
    CHECK(s.Tick(At("ForestTemple", Forest().arrive), 90 * kS).send.empty());
}

TEST_CASE("boss: no intro within 10 s means the fight has begun here, but moves no one in") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    auto a = s.Tick(At("ForestTemple", Forest().arrive), 11 * kS);
    CHECK_FALSE(Has(a, proto::BossState::intro_end));  // no event said we are past the door
    CHECK(States(a) == std::vector{proto::BossState::in_room});  // the heartbeat
    CHECK(s.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: our own intro and death, read with no name, are told to the area rules (Gohma on Longshot)") {
    // 0.11 runs (boss-intro): Gohma's intro is no event the game asks by name; these rules saw it anyway.
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    auto a = s.Tick(At("ForestTemple", Forest().arrive), 11 * kS);  // no intro in 10 s: "fight" here
    REQUIRE(s.phase() == Sync::Phase::fight);
    CHECK(a.intro_here == nullptr);
    a = s.Tick(At("ForestTemple", Forest().arrive, true), 12 * kS);  // the real intro, after the wait
    CHECK(s.phase() == Sync::Phase::intro);
    CHECK(a.intro_here == nullptr);  // no shut-in flag here: told once it has run kMinIntroUs (issue 148)
    a = s.Tick(At("ForestTemple", Forest().arrive, true), 15 * kS);
    CHECK(a.intro_here == &Forest());
    CHECK(a.beaten_here == nullptr);
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, true), 16 * kS).intro_here == nullptr);  // once
    a = s.Tick(At("ForestTemple", Forest().arrive, false), 30 * kS);
    CHECK(a.intro_here == nullptr);
    {
        // The same fight, its death with no reading of the boss: beaten as before, but not told (a guess).
        Sync g;
        g.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
        g.Tick(At("ForestTemple", Forest().arrive), 11 * kS);
        g.Tick(At("ForestTemple", Forest().arrive, true), 12 * kS);
        g.Tick(At("ForestTemple", Forest().arrive, false), 30 * kS);
        CHECK(g.Tick(At("ForestTemple", Forest().arrive, true), 90 * kS).beaten_here == nullptr);
        CHECK(g.phase() == Sync::Phase::outro);
    }
    Local dying = At("ForestTemple", Forest().arrive, true);
    dying.boss_alive = false;  // the walk read it at life 0
    dying.boss_read_dead = true;
    a = s.Tick(dying, 90 * kS);
    CHECK(a.beaten_here == &Forest());
    CHECK(a.intro_here == nullptr);
    // A door's event on the way (not yet in the room) tells nothing.
    Sync w;
    w.Tick(At("ForestTemple", kForestEntrance), 1 * kS);
    CHECK(w.Tick(At("ForestTemple", kForestEntrance, true), 2 * kS).intro_here == nullptr);
}

TEST_CASE("boss: a player only near the room pulls no one, one whose intro started does (issue 148)") {
    // Deku Tree, player test: A came near the boss room; B was moved in and the door shut in B's game
    // while A, still on the way to it, was locked out.
    Sync b;
    b.Tick(At("ForestTemple", kForestEntrance, false, 2), 1 * kS);
    for (std::uint64_t t = 2; t <= 20; t += 2) {
        b.Receive(From(1, Forest(), proto::BossState::in_room));  // A on the way, heartbeat
        CHECK_FALSE(b.Tick(At("ForestTemple", kForestEntrance, false, 2), t * kS).pull);
    }
    // A's intro starts: A is inside and the door has shut behind A. Now B is moved in.
    b.Receive(From(1, Forest(), proto::BossState::intro_start));
    CHECK(b.Tick(At("ForestTemple", kForestEntrance, false, 2), 21 * kS).pull);
}

TEST_CASE("boss: the heartbeat says how far we are, so a late joiner moves in only for a real fight") {
    Sync a;
    auto out = a.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    CHECK(States(out) == std::vector{proto::BossState::in_room});
    out = a.Tick(At("ForestTemple", Forest().arrive), 3 * kS);
    CHECK(States(out) == std::vector{proto::BossState::in_room});  // only near: in_room
    a.Tick(At("ForestTemple", Forest().arrive, true), 4 * kS);      // the intro starts
    out = a.Tick(At("ForestTemple", Forest().arrive, true), 6 * kS);
    // The Forest Temple has no shut-in flag: past the door only once the intro is over (issue 148).
    CHECK(States(out) == std::vector{proto::BossState::in_room});
    a.Tick(At("ForestTemple", Forest().arrive, false), 7 * kS);     // the fight
    out = a.Tick(At("ForestTemple", Forest().arrive, false), 9 * kS);
    CHECK(States(out) == std::vector{proto::BossState::intro_end});
    // A game that joins now hears only the heartbeat: it is moved in.
    Sync late;
    late.Receive(out.send[0].player_number == 0 ? From(1, Forest(), out.send[0].state) : out.send[0]);
    CHECK(late.Tick(At("ForestTemple", kForestEntrance, false, 2), 10 * kS).pull);
    // Leaving the room: the next heartbeat in another room starts from in_room again.
    out = a.Tick(At("ForestTemple", kForestEntrance), 11 * kS);
    CHECK(States(out) == std::vector{proto::BossState::left});
}

TEST_CASE("boss: another player in the boss room pulls us in, five tries at most") {
    // (Our Link never movable here, as one swimming all along: one round only; the next rounds have their own case.)
    Sync s;
    s.Tick(Held(), 1 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    auto a = s.Tick(Held(), 2 * kS);
    REQUIRE(a.pull);
    CHECK(a.pull->room == &Forest());
    CHECK_FALSE(a.pull->by_event);
    const Vec spot = CoopBoss::ArrivalFor(Forest(), 2);
    CHECK(a.pull->to.x == doctest::Approx(spot.x));
    CHECK(a.pull->to.z == doctest::Approx(spot.z));
    // Not again within 3 s.
    CHECK_FALSE(s.Tick(Held(), 3 * kS).pull);
    unsigned pulls = 1;
    for (std::uint64_t t = 5; t <= 30; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));  // the fight goes on
        if (s.Tick(Held(), t * kS).pull) {
            ++pulls;
        }
    }
    CHECK(pulls == Sync::kPullTries);
}

TEST_CASE("boss: row 361: no pull past the door of a boss our game has not made") {
    // meeshmouse, 3 players: Barinade never appeared for player 3. Her placement (and every boss's but Gohma's)
    // is IsIntendedForEventAppear: only the door's appear event makes her in a game, and a pull skips that door.
    for (const char* scene : {"DodongoCavern", "InsideJabuJabuBelly", "ForestTemple", "FireTemple", "WaterTemple",
                              "ShadowTemple", "SpiritTemple"}) {
        CAPTURE(scene);
        const CoopBoss::Room& room = *CoopBoss::RoomOfScene(scene);
        CHECK_FALSE(CoopBoss::AppearBodies(room).empty());
        CHECK_FALSE(CoopBoss::MayMoveIn(room, std::nullopt));
        CHECK_FALSE(CoopBoss::MayMoveIn(room, false));
        CHECK(CoopBoss::MayMoveIn(room, true));
    }
    // Twinrova's room: the sisters are the event's (the merged Twinrova is placed).
    const auto sisters = CoopBoss::AppearBodies(*CoopBoss::RoomOfScene("SpiritTemple"));
    CHECK(std::vector<std::string_view>(sisters.begin(), sisters.end()) ==
          std::vector<std::string_view>{"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"});
    // Gohma is placed: always.
    const CoopBoss::Room& deku = *CoopBoss::RoomOfScene("InsideTheDekuTree");
    CHECK(CoopBoss::AppearBodies(deku).empty());
    CHECK(CoopBoss::MayMoveIn(deku, std::nullopt));

    Sync s;
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    Local unmade = At("ForestTemple", kForestEntrance, false, 2);
    unmade.boss_made.reset();  // not read: no walk, or no boss in our game
    auto a = s.Tick(unmade, 1 * kS);
    CHECK_FALSE(a.pull);
    CHECK(std::count_if(a.log.begin(), a.log.end(), [](const std::string& l) {
              return l.find("not moving in") != std::string::npos;
          }) == 1);
    unmade.boss_made = false;
    for (std::uint64_t t = 2; t <= 20; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        a = s.Tick(unmade, t * kS);
        CHECK_FALSE(a.pull);
        CHECK(std::none_of(a.log.begin(), a.log.end(), [](const std::string& l) {
            return l.find("not moving in") != std::string::npos;  // said once per fight
        }));
    }
    // Once our game has the boss (walked in through the door, then out to the entrance), the pull is as before.
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(At("ForestTemple", kForestEntrance, false, 2), 21 * kS).pull);

    // The Deku Tree: Gohma is placed, a game without a reading is pulled.
    Sync d;
    d.Receive(From(1, deku, proto::BossState::intro_end));
    Local dl = At("InsideTheDekuTree", Vec{7.5f + 80.0f, 50.0f, 67.2f}, false, 2);
    dl.boss_made.reset();
    CHECK(d.Tick(dl, 1 * kS).pull);
}

TEST_CASE("boss: an event of our own lets the scene change take the move") {
    Sync s;
    s.Receive(From(1, Forest(), proto::BossState::intro_start));
    auto a = s.Tick(At("ForestTemple", kForestEntrance, true, 2), 1 * kS);
    REQUIRE(a.pull);
    CHECK(a.pull->by_event);
}

TEST_CASE("boss: no pull from another dungeon, after the fight, or once the room is left") {
    Sync s;
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(At("WaterTemple", Vec{-4.5f, 118.6f, 43.6f}), 1 * kS).pull);
    // Heard 6 s ago and nothing since: over.
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 8 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    s.Receive(From(1, Forest(), proto::BossState::left));
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 9 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    s.Receive(From(1, Forest(), proto::BossState::defeated));
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 10 * kS).pull);
    // Still beaten for this visit, even if someone says in_room again.
    s.Receive(From(3, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 11 * kS).pull);
}

TEST_CASE("boss: a player who comes back to the dungeon during the fight is pulled again") {
    Sync s;
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(At("ForestTemple", kForestEntrance), 1 * kS).pull);
    // We die: a load (nothing readable), then the dungeon's entrance.
    s.Tick(Local{}, 2 * kS);
    s.Tick(At("ForestTemple", Forest().arrive), 2 * kS + 1);  // got in, then died
    s.Tick(At("Graveyard_Adult", Vec{}), 3 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(At("ForestTemple", kForestEntrance), 4 * kS).pull);
}

TEST_CASE("boss: our own intro played here makes us ready to own, a skipped one does not (boss-fails-0115)") {
    // big-run-0115 hs-boss-fix-gohma: the game that played Gohma's intro read unready (the game had not set the
    // intro's HavePlayedEvent flag), so the server handed her to the other game before any stun.
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    CHECK_FALSE(s.OwnIntroPlayed());
    s.Tick(At("ForestTemple", Forest().arrive, true), 2 * kS);
    CHECK_FALSE(s.OwnIntroPlayed());  // (still running)
    s.Tick(At("ForestTemple", Forest().arrive, false), 20 * kS);
    REQUIRE(s.phase() == Sync::Phase::fight);
    CHECK(s.OwnIntroPlayed());
    // Leaving the room forgets it.
    s.Tick(At("ForestTemple", kForestEntrance), 30 * kS);
    CHECK_FALSE(s.OwnIntroPlayed());

    Sync t;  // another player's intro is over: ours is skipped to follow, which is no intro played here
    t.Tick(At("ForestTemple", Forest().arrive, false, 2), 1 * kS);
    t.Tick(At("ForestTemple", Forest().arrive, true, 2), 2 * kS);
    t.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(t.Tick(At("ForestTemple", Forest().arrive, true, 2), 4 * kS).skip_intro);
    t.Tick(At("ForestTemple", Forest().arrive, false, 2), 12 * kS);
    REQUIRE(t.phase() == Sync::Phase::fight);
    CHECK_FALSE(t.OwnIntroPlayed());
}

TEST_CASE("fix-held-intro-asker-0153: under the area's rules an intro counts as skipped only when they skip it") {
    for (const bool skipped : {false, true}) {
        CAPTURE(skipped);
        const auto at = [&](bool event, bool skip) {
            auto l = At("ForestTemple", Forest().arrive, event, 2);
            l.area_rules = true;
            l.area_skip = skip;
            return l;
        };
        Sync s;
        s.Tick(at(false, false), 1 * kS);
        s.Tick(at(true, false), 2 * kS);
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        const auto a = s.Tick(at(true, skipped), 4 * kS);
        CHECK_FALSE(a.skip_intro);
        for (const auto& line : a.log) CHECK(line.find("skipping ours") == std::string::npos);
        s.Tick(at(false, false), 12 * kS);
        REQUIRE(s.phase() == Sync::Phase::fight);
        CHECK(s.OwnIntroPlayed() == !skipped);
    }
}

TEST_CASE("fix-held-intro-asker-0153: an intro that ends before the next tick after its skip counts as skipped") {
    const auto at = [&](bool event, bool skip) {
        auto l = At("ForestTemple", Forest().arrive, event, 2);
        l.area_rules = true;
        l.area_skip = skip;
        return l;
    };
    Sync s;
    s.Tick(at(false, false), 1 * kS);
    s.Tick(at(true, false), 2 * kS);
    s.Tick(at(true, false), 12 * kS);  // the area's rules ask the skip after this tick
    s.Tick(at(false, true), 12 * kS + 100'000);
    REQUIRE(s.phase() == Sync::Phase::fight);
    CHECK_FALSE(s.OwnIntroPlayed());
}

TEST_CASE("boss: our intro is skipped once another player's intro is over") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive, false, 2), 1 * kS);
    s.Tick(At("ForestTemple", Forest().arrive, true, 2), 2 * kS);
    REQUIRE(s.phase() == Sync::Phase::intro);
    s.Receive(From(1, Forest(), proto::BossState::intro_start));
    CHECK_FALSE(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 3 * kS).skip_intro);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 4 * kS).skip_intro);
    // Asked again every 0.5 s while the event runs, for 6 s.
    CHECK_FALSE(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 4 * kS + 100'000).skip_intro);
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 4 * kS + 600'000).skip_intro);
    CHECK_FALSE(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 11 * kS).skip_intro);
    auto a = s.Tick(At("ForestTemple", Forest().arrive, false, 2), 12 * kS);
    CHECK(Has(a, proto::BossState::intro_end));
    CHECK(s.phase() == Sync::Phase::fight);
    // The fight's events (the boss's death) are never skipped.
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 13 * kS).skip_intro);
}

TEST_CASE("boss: a pulled player who arrives in an event treats it as the intro") {
    Sync s;
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    REQUIRE(s.Tick(At("ForestTemple", kForestEntrance, false, 2), 1 * kS).pull);
    auto a = s.Tick(At("ForestTemple", Forest().arrive, true, 2), 1 * kS + 500'000);
    CHECK(Has(a, proto::BossState::in_room));
    CHECK(Has(a, proto::BossState::intro_start));
    CHECK(a.skip_intro);
}

TEST_CASE("boss: messages for rooms this build does not know are dropped") {
    Sync s;
    s.Receive(proto::BossRoom{1, "ForestTemple", 5, proto::BossState::intro_end});  // room 5 is the Water Temple
    s.Receive(proto::BossRoom{1, "NoSuchDungeon", 9, proto::BossState::intro_end});
    s.Receive(proto::TimeOfDay{1, 10, 0});
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 1 * kS).pull);
}

TEST_CASE("boss: Reset forgets everything") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    s.Reset();
    CHECK(s.phase() == Sync::Phase::none);
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance), 2 * kS).pull);
}

TEST_CASE("boss: a clock that steps back does not end the wait for the intro") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 20 * kS);
    // The server clock is estimated again and goes back 5 s: no wrap, no
    // false "no intro" (that needs 10 s in the room).
    auto a = s.Tick(At("ForestTemple", Forest().arrive), 15 * kS);
    CHECK_FALSE(Has(a, proto::BossState::intro_end));
    CHECK(s.phase() == Sync::Phase::waiting);
    a = s.Tick(At("ForestTemple", Forest().arrive), 29 * kS);
    CHECK(s.phase() == Sync::Phase::waiting);
    a = s.Tick(At("ForestTemple", Forest().arrive), 30 * kS);
    CHECK(s.phase() == Sync::Phase::fight);  // no intro for 10 s (it moves no one in: issue 148)
    CHECK_FALSE(Has(a, proto::BossState::intro_end));
}

TEST_CASE("boss: a player who walks out during the fight is pulled back") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive, false, 2), 1 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    auto a = s.Tick(At("ForestTemple", kForestEntrance, false, 2), 2 * kS);
    CHECK(Has(a, proto::BossState::left));
    CHECK(a.pull);
}

namespace {

Local Alive(Vec p, bool event, std::optional<bool> alive, std::uint8_t self = 2) {
    Local l = At("ForestTemple", p, event, self);
    l.boss_alive = alive;
    l.boss_read_dead = alive == false;  // these fights' deaths are read at life 0
    return l;
}

// In the room with the fight begun (the intro played).
void ToFight(Sync& s, std::uint8_t self = 2) {
    s.Tick(Alive(Forest().arrive, false, true, self), 1 * kS);
    s.Tick(Alive(Forest().arrive, true, true, self), 2 * kS);
    s.Tick(Alive(Forest().arrive, false, true, self), 5 * kS);
    REQUIRE(s.phase() == Sync::Phase::fight);
}

} // namespace

TEST_CASE("boss: an event in the fight with the boss alive is not its death (issue 109)") {
    Sync s;
    ToFight(s);
    // A grab or a phase change: an event, the boss still there.
    auto a = s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::outro);
    // The heartbeat goes on while it is decided (the fight: intro_end).
    a = s.Tick(Alive(Forest().arrive, true, true), 33 * kS);
    CHECK(Has(a, proto::BossState::intro_end));
    // It ends with the boss alive: back to the fight, nothing beaten.
    a = s.Tick(Alive(Forest().arrive, false, true), 36 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::fight);

    // Walking out now: still a fight elsewhere, so pulled back.
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    a = s.Tick(Alive(kForestEntrance, false, true), 37 * kS);
    CHECK(Has(a, proto::BossState::left));
    CHECK(a.pull);
}

TEST_CASE("boss: the boss gone during the event is its death") {
    Sync s;
    ToFight(s);
    s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
    auto a = s.Tick(Alive(Forest().arrive, true, false), 34 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::outro);
    s.Tick(Alive(Forest().arrive, false, false), 50 * kS);
    CHECK(s.phase() == Sync::Phase::done);
    // Walking out of a beaten room: not pulled back (allowed).
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    a = s.Tick(Alive(kForestEntrance, false, false), 51 * kS);
    CHECK_FALSE(a.pull);
}

TEST_CASE("boss: an event that runs 15 s is the death even if the boss is still seen") {
    Sync s;
    ToFight(s);
    s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
    auto a = s.Tick(Alive(Forest().arrive, true, true), 44 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    a = s.Tick(Alive(Forest().arrive, true, true), 45 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    s.Tick(Alive(Forest().arrive, false, true), 60 * kS);
    CHECK(s.phase() == Sync::Phase::done);
}

TEST_CASE("boss: a long event with the boss at full life is not its death (Gohma's ceiling intro)") {
    // The Deku Tree: a 2 s event on entry is taken as the intro; Gohma's own intro (on the
    // ceiling, then three camera shots) starts later and runs over 15 s, Gohma at full life.
    Sync s;
    ToFight(s);
    Local l = Alive(Forest().arrive, true, true);
    l.boss_hurt = false;
    s.Tick(l, 30 * kS);
    REQUIRE(s.phase() == Sync::Phase::outro);
    auto a = s.Tick(l, 46 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    a = s.Tick(l, 60 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    // The scene ends, Gohma alive: the fight goes on.
    l.event = false;
    a = s.Tick(l, 61 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::fight);
    // Once hurt, a long event is the death again (a body left with its life unread).
    l.event = true;
    l.boss_hurt = true;
    s.Tick(l, 80 * kS);
    a = s.Tick(l, 96 * kS);
    CHECK(Has(a, proto::BossState::defeated));
}

TEST_CASE("boss: the boss dead when the event starts is the death at once, with no reading once the event is over here") {
    Sync s;
    ToFight(s);
    auto a = s.Tick(Alive(Forest().arrive, true, false), 30 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    Sync t;
    ToFight(t);
    a = t.Tick(Alive(Forest().arrive, true, std::nullopt), 30 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));  // no reading: a scene change looks the same (row 149)
    t.Tick(Alive(Forest().arrive, false, std::nullopt), 31 * kS);
    a = t.Tick(Alive(Forest().arrive, false, std::nullopt), 33 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    // A reading lost during the event: decided after its end, still in the room.
    Sync u;
    ToFight(u);
    u.Tick(Alive(Forest().arrive, true, true), 30 * kS);
    a = u.Tick(Alive(Forest().arrive, false, std::nullopt), 33 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    a = u.Tick(Alive(Forest().arrive, false, std::nullopt), 35 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(u.phase() == Sync::Phase::done);
}

// G2 review: what the fight's guesses send must never reach the beaten record: neither beaten_here nor a message
// CoopBossBeaten::ProvenDeath takes. The record is written into absent players' saves, for good.
bool Recorded(const Actions& a) {
    if (a.beaten_here != nullptr) {
        return true;
    }
    return std::any_of(a.send.begin(), a.send.end(), [](const proto::BossRoom& m) {
        return CoopBossBeaten::ProvenDeath(proto::Message{m}).has_value();
    });
}

TEST_CASE("boss: a heuristic Defeat never reaches the record") {
    // 1. An event in the fight with the boss not read (coop_boss.cpp: GuessedOver once it is over and we are still here).
    Sync s;
    ToFight(s);
    s.Tick(Alive(Forest().arrive, true, std::nullopt), 30 * kS);
    s.Tick(Alive(Forest().arrive, false, std::nullopt), 31 * kS);
    auto a = s.Tick(Alive(Forest().arrive, false, std::nullopt), 33 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));  // the pull still ends
    CHECK_FALSE(Recorded(a));
    // 2. A long event with the boss hurt and still read alive (Morpha's grab, Phantom Ganon's paintings).
    Sync t;
    ToFight(t);
    Local l = Alive(Forest().arrive, true, true);
    l.boss_hurt = true;
    t.Tick(l, 30 * kS);
    a = t.Tick(l, 46 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK_FALSE(Recorded(a));
    // 3. The event ends with the reading lost.
    Sync u;
    ToFight(u);
    u.Tick(Alive(Forest().arrive, true, true), 30 * kS);
    a = u.Tick(Alive(Forest().arrive, false, std::nullopt), 33 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));  // decided 2 s on, still here (review of 0cda04cf)
    a = u.Tick(Alive(Forest().arrive, false, std::nullopt), 35 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK_FALSE(Recorded(a));
    // 4. Gone without any reading at life 0 (a body never read this scene): a guess too.
    Sync w;
    ToFight(w);
    Local gone = Alive(Forest().arrive, true, false);
    gone.boss_read_dead = false;
    a = w.Tick(gone, 30 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));  // decided when the event ends here (row 149, run 074938)
    gone.event = false;
    w.Tick(gone, 31 * kS);
    a = w.Tick(gone, 33 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK_FALSE(Recorded(a));
    Sync x;
    ToFight(x);
    x.Tick(Alive(Forest().arrive, true, true), 30 * kS);  // provisional
    x.Tick(gone, 31 * kS);                                 // gone in the event (gone.event is false here: it ended)
    a = x.Tick(gone, 33 * kS + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK_FALSE(Recorded(a));
    // A proven death (a body read at life 0) reaches it, once.
    Sync v;
    ToFight(v);
    a = v.Tick(Alive(Forest().arrive, true, false), 30 * kS);
    CHECK(a.beaten_here == &Forest());
    CHECK(Recorded(a));
    CHECK_FALSE(Recorded(v.Tick(Alive(Forest().arrive, true, false), 31 * kS)));
}

TEST_CASE("boss: an event right after a skipped intro is not the boss's death (integrate-p8)") {
    // B in its intro; A's intro is over: B skips. B's event ends, and 0.1 s later the next one
    // starts (the skipped intro's next shot), with no reading of the boss.
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive, false, 2), 1 * kS);
    s.Tick(At("ForestTemple", Forest().arrive, true, 2), 2 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, true, 2), 3 * kS).skip_intro);
    auto a = s.Tick(At("ForestTemple", Forest().arrive, false, 2), 4 * kS);
    CHECK(Has(a, proto::BossState::intro_end));
    REQUIRE(s.phase() == Sync::Phase::fight);
    a = s.Tick(At("ForestTemple", Forest().arrive, true, 2), 4 * kS + 100'000);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::fight);
    bool said = false;
    for (const auto& line : a.log) said |= line.find("not the boss's death") != std::string::npos;
    CHECK(said);
    s.Tick(At("ForestTemple", Forest().arrive, false, 2), 8 * kS);
    CHECK(s.phase() == Sync::Phase::fight);
    // So the fight goes on: B walks out and is pulled back by A's fight.
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    a = s.Tick(At("ForestTemple", kForestEntrance, false, 2), 9 * kS);
    CHECK(Has(a, proto::BossState::left));
    CHECK(a.pull);
    // Later in a fight (past kMinFightUs), an event with no reading is the death as before.
    Sync t;
    t.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    t.Tick(At("ForestTemple", Forest().arrive, true), 2 * kS);
    t.Tick(At("ForestTemple", Forest().arrive, false), 6 * kS);  // a 4 s intro (kMinIntroUs is 3 s)
    REQUIRE(t.phase() == Sync::Phase::fight);
    a = t.Tick(At("ForestTemple", Forest().arrive, true), 6 * kS + Sync::kMinFightUs);
    CHECK_FALSE(Has(a, proto::BossState::defeated));  // decided once it is over, still here (row 149)
    t.Tick(At("ForestTemple", Forest().arrive, false), 7 * kS + Sync::kMinFightUs);
    a = t.Tick(At("ForestTemple", Forest().arrive, false), 9 * kS + Sync::kMinFightUs + kS / 2);
    CHECK(Has(a, proto::BossState::defeated));
}

TEST_CASE("boss: a shut boss door left in a save by an older build is opened once per load (issue 148)") {
    CoopBoss::StaleBossFlags stale;
    std::set<std::string> set{"InsideTheDekuTree_BossArea_ShutIn", "FireTemple_BossGroundChange"};
    const auto is_set = [&](std::string_view n) { return set.contains(std::string(n)); };
    // Loading: nothing yet. Then the dungeon, Link at its entrance: both set flags, once.
    CHECK(stale.Check(std::nullopt, std::nullopt, is_set).empty());
    CHECK(stale.Check(std::string("InsideTheDekuTree"), std::nullopt, is_set).empty());  // place not read yet
    auto out = stale.Check(std::string("InsideTheDekuTree"), Vec{0.0f, 0.0f, 0.0f}, is_set);
    CHECK(out.size() == 2);
    CHECK(stale.Check(std::string("InsideTheDekuTree"), Vec{0.0f, 0.0f, 0.0f}, is_set).empty());  // once
    // A reload into the same scene checks again.
    stale.Check(std::nullopt, std::nullopt, is_set);
    CHECK(stale.Check(std::string("InsideTheDekuTree"), Vec{0.0f, 0.0f, 0.0f}, is_set).size() == 2);
    // Loaded straight into a boss room (a real fight, a respawn there): left alone.
    stale.Check(std::nullopt, std::nullopt, is_set);
    CHECK(stale.Check(std::string("ForestTemple"), Forest().arrive, is_set).empty());
    // Nothing set: nothing to do.
    set.clear();
    stale.Check(std::nullopt, std::nullopt, is_set);
    CHECK(stale.Check(std::string("Graveyard_Child"), Vec{}, is_set).empty());
}

TEST_CASE("boss: Ganondorf's door left without its chain in a save is chained again, no other boss door is") {
    CoopBoss::StaleBossFlags stale;
    const std::set<std::string> set{"IsChainLockDoorOpen.4569037702968299446",    // Ganondorf's
                                    "IsChainLockDoorOpen.11429592239509371885"};  // Phantom Ganon's: a plain walk in
    const auto is_set = [&](std::string_view n) { return set.contains(std::string(n)); };
    const auto out = stale.Check(std::string("InsideGanonCastle"), Vec{0.0f, 0.0f, 0.0f}, is_set);
    REQUIRE(out.size() == 1);
    CHECK(out[0] == "IsChainLockDoorOpen.4569037702968299446");
}

TEST_CASE("boss: fix-boss-intro-unmade-0143: our own fight's floor is kept, an intro played with no boss is put back") {
    CoopBoss::StaleBossFlags stale;
    std::set<std::string> set{"FireTemple_BossGroundChange", "DodongoCavern_BossGroundChange"};
    const auto is_set = [&](std::string_view n) { return set.contains(std::string(n)); };
    const auto load = [&](bool session = true) {
        stale.Check(std::nullopt, std::nullopt, is_set);
        return stale.Check(std::string("FireTemple"), Vec{0.0f, 0.0f, 0.0f}, is_set, session);
    };
    // No appear flag of ours: both floors are stale (issue 148), cleared as before.
    CHECK(load().size() == 2);
    // Our own Volvagia fight is on in this save (her appear flag set): her floor stays, Dodongo's stale one goes.
    set.insert("Enemy_DungeonBoss_Volvagia_BossAppear");
    auto out = load();
    REQUIRE(out.size() == 1);
    CHECK(out[0] == "DodongoCavern_BossGroundChange");
    CHECK_FALSE(CoopBoss::StaleBossFlags::IsIntroMend(out[0]));
    // Her intro played here with no Volvagia ever made (the flow asked alone): the played flag goes back, in a
    // session only, so room 26's asker is there again and the door makes her.
    set = {"HavePlayedEvent.Dm_FireTemple_BossIn"};
    out = load();
    REQUIRE(out.size() == 1);
    CHECK(out[0] == "HavePlayedEvent.Dm_FireTemple_BossIn");
    CHECK(CoopBoss::StaleBossFlags::IsIntroMend(out[0]));
    CHECK(load(false).empty());  // solo or co-op idle: nothing changes
    // Made (her appear flag set: a fight on, or a Game Over in it) or beaten: left alone.
    set.insert("Enemy_DungeonBoss_Volvagia_BossAppear");
    CHECK(load().empty());
    set = {"HavePlayedEvent.Dm_FireTemple_BossIn", "HavePlayedEvent.SageOfFire_DefeatBoss"};
    CHECK(load().empty());
    // Her death played here as the flow alone (a copy's: no setting, the beaten set waits for G2): left alone too.
    set = {"HavePlayedEvent.Dm_FireTemple_BossIn", "HavePlayedEvent.Dm_FireTemple_BossOut"};
    CHECK(load().empty());
    // boss-guest-kill-end: beaten here, the floor is what the room makes the warp and the heart container from: it
    // stays, alone or in a session, for the death setting and for the flow alone. The other boss's stale one goes.
    for (const char* death : {"HavePlayedEvent.SageOfFire_DefeatBoss", "HavePlayedEvent.Dm_FireTemple_BossOut"}) {
        set = {"FireTemple_BossGroundChange", "DodongoCavern_BossGroundChange", death};
        for (const bool session : {false, true}) {
            out = load(session);
            REQUIRE(out.size() == 1);
            CHECK(out[0] == "DodongoCavern_BossGroundChange");
        }
    }
    for (const char* death : {"HavePlayedEvent.Get_StoneOfFire_DefeatBoss", "HavePlayedEvent.Dm_DodongoCave_BossOut"}) {
        set = {"FireTemple_BossGroundChange", "DodongoCavern_BossGroundChange", death};
        out = load();
        REQUIRE(out.size() == 1);
        CHECK(out[0] == "FireTemple_BossGroundChange");
    }
    // In the boss room: nothing (as before).
    set = {"HavePlayedEvent.Dm_FireTemple_BossIn"};
    stale.Check(std::nullopt, std::nullopt, is_set);
    CHECK(stale.Check(std::string("ForestTemple"), Forest().arrive, is_set, true).empty());
}

TEST_CASE("boss: Phantom Ganon's appear flag from another player is put back in a save that never met him") {
    CoopBoss::StaleBossFlags stale;
    // SageOfForest_IsBefore_Step08 is 1 until his death: it says nothing about having met him.
    std::set<std::string> set{"ForestTemple_SageOfForest_BossAppearance", "SageOfForest_IsBefore_Step08"};
    std::optional<std::string> step = "Step06_2";
    const auto is_set = [&](std::string_view n) { return set.contains(std::string(n)); };
    const auto quest = [&](std::uint32_t hash) -> std::optional<std::uint32_t> {
        if (hash != 0xa9632ccau || !step) return std::nullopt;  // SageOfForest
        return coop::protocol::flag_hash(*step);
    };
    const auto load = [&](const Vec& at, bool session = true) {
        stale.Check(std::nullopt, std::nullopt, is_set, session, quest);
        return stale.Check(std::string("ForestTemple"), at, is_set, session, quest);
    };
    const Vec outside{0.0f, 0.0f, 0.0f};
    const auto out = load(outside);
    REQUIRE(out.size() == 1);
    CHECK(out[0] == "ForestTemple_SageOfForest_BossAppearance");
    CHECK_FALSE(CoopBoss::StaleBossFlags::IsIntroMend(out[0]));
    CHECK(load(outside, false).empty());      // solo or co-op idle: nothing changes
    CHECK(load(Forest().arrive).empty());     // in the boss room: maybe a real fight
    step = "Step07";  // the room's area, just before his appearance
    CHECK(load(outside).size() == 1);
    // Met here, the fight left alive (IsBefore_Step08 still 1): the room has no asker, only this flag makes him.
    step = "Step08";
    CHECK(load(outside).empty());
    step = "Step09";  // beaten
    CHECK(load(outside).empty());
    step = "Complete";
    CHECK(load(outside).empty());
    step = "no such step";
    CHECK(load(outside).empty());
    step.reset();  // the quest not read
    CHECK(load(outside).empty());
}

TEST_CASE("boss: the boss's bodies are the boss actor, and Koume and Kotake for Twinrova") {
    for (const auto& room : CoopBoss::Rooms()) {
        const auto bodies = CoopBoss::Bodies(room);
        REQUIRE_FALSE(bodies.empty());
        CHECK(bodies[0] == room.boss);
        for (const auto name : bodies) {
            CHECK(name.find("_Egg") == std::string_view::npos);
            CHECK(name.find("Baby") == std::string_view::npos);
            CHECK(name.find("Bullet") == std::string_view::npos);
        }
    }
    const auto* twinrova = CoopBoss::RoomOfScene("SpiritTemple");
    REQUIRE(twinrova != nullptr);
    CHECK(CoopBoss::Bodies(*twinrova).size() == 3);
    CHECK(CoopBoss::Bodies(Forest()).size() == 1);
}

// Issue 148: the move-in waits until the leader is really in the boss room.
namespace {

const CoopBoss::Room& Deku() {
    return *CoopBoss::RoomOfScene("InsideTheDekuTree");
}
// Inside Gohma's circle but on the way to its door (the circle takes that in).
constexpr Vec kDekuOnTheWay{7.5f, 47.0f, 97.0f};
// Elsewhere in the Deku Tree: below the room's height band.
constexpr Vec kDekuElsewhere{0.0f, 0.0f, 0.0f};

Local DekuAt(Vec p, bool event, std::optional<bool> shut_in, std::uint8_t self) {
    Local l = At("InsideTheDekuTree", p, event, self);
    l.shut_in = shut_in;
    return l;
}

// A's messages as B hears them.
void Relay(const Actions& from_a, Sync& b) {
    for (auto m : from_a.send) {
        m.player_number = 1;
        b.Receive(m);
    }
}

bool Logged(const Actions& a, std::string_view text) {
    for (const auto& line : a.log) {
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}

bool Committed(const Actions& a) {
    return Has(a, proto::BossState::intro_start) || Has(a, proto::BossState::intro_end);
}

} // namespace

TEST_CASE("boss: the Deku Tree has a shut-in flag, the other rooms none") {
    CHECK(CoopBoss::ShutInFlag(Deku()) == "InsideTheDekuTree_BossArea_ShutIn");
    for (const auto& r : CoopBoss::Rooms()) {
        if (r.index != 0) CHECK(CoopBoss::ShutInFlag(r).empty());
    }
}

TEST_CASE("boss: A on the way to Gohma's door moves no one, A shut in moves B (issue 148)") {
    Sync a;
    Sync b;
    REQUIRE(CoopBoss::Inside(Deku(), kDekuOnTheWay));
    REQUIRE_FALSE(CoopBoss::Inside(Deku(), kDekuElsewhere));
    std::uint64_t t = 1 * kS;
    const auto step = [&](Vec pa, bool event, bool shut) {
        Actions out = a.Tick(DekuAt(pa, event, shut, 1), t);
        Relay(out, b);
        Actions bo = b.Tick(DekuAt(kDekuElsewhere, false, false, 2), t);
        t += 250'000;
        return std::pair{std::move(out), std::move(bo)};
    };
    // A walks into the circle on the way; the door opening is an event of 5 s (longer than
    // kMinIntroUs) with A still outside: the game's flag says A is not shut in.
    for (int i = 0; i < 8; ++i) CHECK_FALSE(step(kDekuOnTheWay, false, false).second.pull);
    for (int i = 0; i < 20; ++i) CHECK_FALSE(step(kDekuOnTheWay, true, false).second.pull);
    {
        const auto [out, bo] = step(kDekuOnTheWay, false, false);
        CHECK_FALSE(bo.pull);
        CHECK_FALSE(Committed(out));
        CHECK(Logged(out, "not the intro"));
    }
    CHECK(a.phase() == Sync::Phase::waiting);
    // Text boxes or Navi on the way: still nothing; 20 s of heartbeats say only in_room.
    for (int i = 0; i < 80; ++i) {
        const auto [out, bo] = step(kDekuOnTheWay, i % 10 < 3, false);
        CHECK_FALSE(bo.pull);
        CHECK_FALSE(Committed(out));
    }
    // A reaches the door's cutscene: the door shuts behind A and the game sets ShutIn. Now B moves in.
    bool pulled = false;
    bool said = false;
    for (int i = 0; i < 8 && !pulled; ++i) {
        const auto [out, bo] = step(Deku().arrive, true, true);
        said = said || (Has(out, proto::BossState::intro_start) && Logged(out, "past the door (shut in)"));
        CHECK_FALSE(out.pull);  // A, in the room, is never moved
        pulled = bo.pull.has_value();
    }
    CHECK(said);
    CHECK(pulled);
}

TEST_CASE("boss: the area rules hear of our intro only once we are past the door (issue 148)") {
    // The older rules tell the area rules (coop_boss_scenes) "our game runs the intro"; they send
    // intro_start and move every other game in the area to the room's start. Told at the first event in
    // Gohma's circle (which takes in the way to her door), the door's own event pulled the others in
    // while the leader still stood outside.
    Sync a;
    std::uint64_t t = 1 * kS;
    const auto tick = [&](Vec p, bool event, std::optional<bool> shut) {
        Actions out = a.Tick(DekuAt(p, event, shut, 1), t);
        t += 250'000;
        return out;
    };
    tick(kDekuOnTheWay, false, false);
    // The door opening (and texts) on the way, 6 s, not shut in: nothing told.
    for (int i = 0; i < 24; ++i) CHECK(tick(kDekuOnTheWay, true, false).intro_here == nullptr);
    CHECK(tick(kDekuOnTheWay, false, false).intro_here == nullptr);
    // Came into the room with an event running, still not shut in: nothing told either.
    for (int i = 0; i < 8; ++i) CHECK(tick(Deku().arrive, true, false).intro_here == nullptr);
    // The door shuts behind A: told, once.
    int told = 0;
    for (int i = 0; i < 12; ++i) told += tick(Deku().arrive, true, true).intro_here == &Deku() ? 1 : 0;
    CHECK(told == 1);
}

TEST_CASE("boss: in a room with no shut-in flag a short event is not told as the intro (issue 148)") {
    Sync s;
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    // A 2 s event (a door, a text): shorter than kMinIntroUs, never told.
    for (std::uint64_t t = 2 * kS; t <= 4 * kS; t += kS / 2) {
        CHECK(s.Tick(At("ForestTemple", Forest().arrive, true), t).intro_here == nullptr);
    }
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, false), 4 * kS + kS / 2).intro_here == nullptr);
    CHECK(s.phase() == Sync::Phase::waiting);
    // The real intro: told while it still runs (the area rules then see it end), once.
    int told = 0;
    for (std::uint64_t t = 6 * kS; t <= 20 * kS; t += kS / 2) {
        told += s.Tick(At("ForestTemple", Forest().arrive, true), t).intro_here == &Forest() ? 1 : 0;
    }
    CHECK(told == 1);
    CHECK(s.Tick(At("ForestTemple", Forest().arrive, false), 21 * kS).intro_here == nullptr);
    CHECK(s.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: in the Deku Tree an event that ends with A not shut in moves no one (issue 148)") {
    Sync a;
    a.Tick(DekuAt(kDekuOnTheWay, false, false, 1), 1 * kS);
    a.Tick(DekuAt(kDekuOnTheWay, true, false, 1), 2 * kS);
    auto out = a.Tick(DekuAt(kDekuOnTheWay, false, false, 1), 20 * kS);  // long, but not shut in
    CHECK_FALSE(Committed(out));
    CHECK(a.phase() == Sync::Phase::waiting);
    // Still not shut in 10 s later: the fight counts here, but nobody is moved in.
    out = a.Tick(DekuAt(kDekuOnTheWay, false, false, 1), 31 * kS);
    CHECK(a.phase() == Sync::Phase::fight);
    CHECK_FALSE(Committed(out));
    // The intro seen before (no event) and the flag set: past the door, the fight is on.
    out = a.Tick(DekuAt(Deku().arrive, false, true, 1), 32 * kS);
    CHECK(Has(out, proto::BossState::intro_end));
    out = a.Tick(DekuAt(Deku().arrive, false, true, 1), 35 * kS);
    CHECK(States(out) == std::vector{proto::BossState::intro_end});
}

TEST_CASE("boss: with no shut-in flag a short event near the room is not the intro (issue 148)") {
    Sync a;
    a.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    a.Tick(At("ForestTemple", Forest().arrive, true), 2 * kS);
    auto out = a.Tick(At("ForestTemple", Forest().arrive, false), 3 * kS);  // 1 s: a door, a text
    CHECK_FALSE(Committed(out));
    CHECK(a.phase() == Sync::Phase::waiting);
    a.Tick(At("ForestTemple", Forest().arrive, true), 4 * kS);
    out = a.Tick(At("ForestTemple", Forest().arrive, false), 12 * kS);  // the real intro
    CHECK(Has(out, proto::BossState::intro_end));
    CHECK(a.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: shut in with no event running is not told as an intro (fix-gohma-guest-pulled-0152)") {
    // The host's fights were forgotten in the middle of Gohma's: in the room, the door's flag still set, no event.
    Sync a;
    std::uint64_t t = 1 * kS;
    for (int i = 0; i < 60; ++i, t += kS / 4) {
        CHECK(a.Tick(DekuAt(Deku().arrive, false, true, 1), t).intro_here == nullptr);
    }
    CHECK(a.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: an intro that begins after the door's flag is told when it begins, once") {
    Sync a;
    a.Tick(DekuAt(Deku().arrive, false, true, 1), 1 * kS);
    CHECK(a.Tick(DekuAt(Deku().arrive, false, true, 1), 2 * kS).intro_here == nullptr);
    int told = 0;
    for (std::uint64_t t = 3 * kS; t < 20 * kS; t += kS / 4) {
        told += a.Tick(DekuAt(Deku().arrive, true, true, 1), t).intro_here == &Deku() ? 1 : 0;
    }
    CHECK(told == 1);
}

namespace {
// In `room` where its boss is beaten in our game's save (Gohma's room keeps its saved shut-in flag), no boss there.
Local BeatenAt(const CoopBoss::Room& room, bool event) {
    Local l = At(std::string(room.scene).c_str(), room.arrive, event);
    l.boss_made = false;
    l.boss_alive = false;
    l.beaten = true;
    if (!CoopBoss::ShutInFlag(room).empty()) l.shut_in = true;
    return l;
}
} // namespace

TEST_CASE("boss: a room whose boss is beaten in the loaded save is no fight, for every boss (fix-gohma-guest-pulled-0152)") {
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        for (const bool late : {false, true}) {   // (the quest unread in the first moments)
            CAPTURE(room.scene);
            CAPTURE(late);
            Sync host;
            Sync guest;
            bool told = false;
            for (int i = 0; i < 120; ++i) {
                const std::uint64_t t = 1 * kS + static_cast<std::uint64_t>(i) * kS / 4;
                Local l = BeatenAt(room, i < 3);   // the game's own start event, 0.6 s
                if (late && i < 2) l.beaten.reset();
                const Actions a = host.Tick(l, t);
                CHECK(a.beaten_here == nullptr);
                CHECK_FALSE(Has(a, proto::BossState::defeated));
                if (!late) {
                    CHECK(a.intro_here == nullptr);
                    CHECK(a.send.empty());
                }
                if (i >= 2) CHECK(host.phase() == Sync::Phase::done);
                told = told || a.intro_here != nullptr;
                Relay(a, guest);
                Local g = At(std::string(room.scene).c_str(), Vec{room.arrive.x, room.arrive.y - 500.0f, room.arrive.z}, false, 2);
                g.beaten = true;
                if (i >= 2) CHECK_FALSE(guest.Tick(g, t).pull.has_value());
            }
            if (!late) CHECK_FALSE(told);
        }
    }
}

TEST_CASE("boss: a boss that stands is a fight whatever the save's quest says, and its death here still counts") {
    Sync a;
    Local l = BeatenAt(Forest(), false);
    a.Tick(l, 1 * kS);
    CHECK(a.phase() == Sync::Phase::done);
    l.boss_alive = true;   // (a shared quest ahead of the room)
    CHECK(Has(a.Tick(l, 2 * kS), proto::BossState::in_room));
    CHECK(a.phase() == Sync::Phase::waiting);
    std::uint64_t t = 3 * kS;
    for (; t < 40 * kS; t += kS) a.Tick(l, t);
    CHECK(a.phase() == Sync::Phase::fight);

    // One alive in the save: her death sets the quest, which must not end the fight unsaid.
    Sync b;
    l.beaten = false;
    for (t = 1 * kS; t < 5 * kS; t += kS) b.Tick(l, t);
    l.event = true;
    for (int i = 0; i < 5; ++i) b.Tick(l, t += kS);
    l.event = false;
    for (int i = 0; i < 20; ++i) b.Tick(l, t += kS);
    CHECK(b.phase() == Sync::Phase::fight);
    l.beaten = true;
    l.boss_alive = false;
    l.boss_read_dead = true;
    b.Tick(l, t += kS / 4);
    CHECK(b.phase() == Sync::Phase::fight);
    l.event = true;
    const Actions died = b.Tick(l, t += kS / 4);
    CHECK(Has(died, proto::BossState::defeated));
    CHECK(died.beaten_here == &Forest());
}

TEST_CASE("boss: the group's progress put back late makes the empty room no fight, an unread boss's death does not") {
    Sync a;
    Local l = BeatenAt(Forest(), false);
    l.beaten = false;
    a.Tick(l, 1 * kS);
    CHECK(a.phase() == Sync::Phase::waiting);
    l.beaten = true;
    a.Tick(l, 2 * kS);
    CHECK(a.phase() == Sync::Phase::done);

    Sync b;
    l.beaten = false;
    l.boss_alive.reset();
    b.Tick(l, 1 * kS);
    l.beaten = true;
    b.Tick(l, 2 * kS);
    CHECK(b.phase() == Sync::Phase::waiting);
}

TEST_CASE("boss: others who fight in the room keep it a fight, though our own save has the boss beaten") {
    Sync a;
    a.Receive(From(2, Forest(), proto::BossState::intro_end));
    a.Tick(BeatenAt(Forest(), false), 1 * kS);
    CHECK(a.phase() == Sync::Phase::waiting);
    a.Receive(From(2, Forest(), proto::BossState::left));
    const Actions over = a.Tick(BeatenAt(Forest(), false), 2 * kS);
    CHECK(a.phase() == Sync::Phase::done);
    CHECK(Has(over, proto::BossState::left));
}

TEST_CASE("boss: two players with the boss beaten in a third's fight: neither ends it, nor keeps it on once it is left") {
    Sync a;
    Sync c;
    for (int i = 0; i < 120; ++i) {
        const std::uint64_t t = 1 * kS + static_cast<std::uint64_t>(i) * kS / 4;
        if (i < 80 && i % 8 == 0) {
            a.Receive(From(3, Deku(), proto::BossState::intro_end));
            c.Receive(From(3, Deku(), proto::BossState::intro_end));
        } else if (i == 80) {
            a.Receive(From(3, Deku(), proto::BossState::left));
            c.Receive(From(3, Deku(), proto::BossState::left));
        }
        // The start event, then one in the fight (a chest, a text).
        Local l = BeatenAt(Deku(), (i >= 4 && i < 7) || (i >= 60 && i < 64));
        const Actions from_a = a.Tick(l, t);
        for (auto m : from_a.send) {
            m.player_number = 1;
            c.Receive(m);
        }
        l.self = 2;
        const Actions from_c = c.Tick(l, t);
        for (auto m : from_c.send) {
            m.player_number = 2;
            a.Receive(m);
        }
        for (const Actions* out : {&from_a, &from_c}) {
            CHECK_FALSE(Committed(*out));
            CHECK_FALSE(Has(*out, proto::BossState::defeated));
            CHECK(out->intro_here == nullptr);
            CHECK_FALSE(out->skip_intro);
        }
        if (i == 79) CHECK(a.phase() == Sync::Phase::fight);
        if (i >= 81) {
            CHECK(a.phase() == Sync::Phase::done);
            CHECK(c.phase() == Sync::Phase::done);
        }
    }
}

TEST_CASE("boss: two players past the door before their quest was read do not hold each other in a fight") {
    Sync a;
    Sync c;
    for (int i = 0; i < 20; ++i) {
        const std::uint64_t t = 1 * kS + static_cast<std::uint64_t>(i) * kS / 4;
        Local l = BeatenAt(Deku(), false);
        if (i < 4) l.beaten.reset();
        for (auto m : a.Tick(l, t).send) {
            m.player_number = 1;
            c.Receive(m);
        }
        l.self = 2;
        for (auto m : c.Tick(l, t).send) {
            m.player_number = 2;
            a.Receive(m);
        }
        if (i >= 6) {
            CHECK(a.phase() == Sync::Phase::done);
            CHECK(c.phase() == Sync::Phase::done);
        }
    }
}

TEST_CASE("boss: a kept save load ends the fight we stood in, with no kill told (fix-gohma-guest-pulled-0152)") {
    // System > Load in the fight: the same room's scene comes back with a short start event, the boss not there.
    for (const bool beaten : {false, true}) {
        CAPTURE(beaten);
        Sync a;
        CoopBoss::OwnLoads loads;
        const auto tick = [&](Local l, std::uint64_t t) {
            l.title = loads.Out(l.scene.has_value(), t);
            return a.Tick(l, t);
        };
        Local l = DekuAt(Deku().arrive, true, true, 1);
        l.boss_alive = true;
        l.beaten = false;
        std::uint64_t t = 1 * kS;
        tick(l, t);
        l.event = false;
        for (; t < 30 * kS; t += kS) tick(l, t);
        REQUIRE(a.phase() == Sync::Phase::fight);
        Local none;
        none.self = 1;
        tick(none, t += kS / 4);
        loads.Loaded();
        CHECK(Has(tick(none, t += kS / 4), proto::BossState::left));
        CHECK_FALSE(a.InRoom());
        CHECK(tick(none, t += kS / 4).send.empty());
        l.boss_alive = false;
        l.beaten = beaten;
        for (int i = 0; i < 40; ++i) {
            l.event = i < 3;
            const Actions out = tick(l, t += kS / 4);
            CHECK_FALSE(Has(out, proto::BossState::defeated));
            CHECK(out.beaten_here == nullptr);
        }
        CHECK(a.phase() == (beaten ? Sync::Phase::done : Sync::Phase::fight));
    }
}

TEST_CASE("boss: our own save loads: out of the room once, and only the last load's fight is kept at the reset") {
    CoopBoss::OwnLoads l;
    CHECK_FALSE(l.Out(true, 1 * kS));
    l.Loaded();
    CHECK(l.Out(false, 1 * kS));
    CHECK_FALSE(l.Out(false, 1 * kS + 1));
    l.Loaded();   // the old scene still reads: held till it goes, never for long
    CHECK(l.Out(true, 2 * kS));
    CHECK(l.Out(true, 3 * kS));
    CHECK(l.Out(false, 3 * kS + 1));
    CHECK_FALSE(l.Out(true, 3 * kS + 2));
    l.Loaded();
    CHECK(l.Out(true, 10 * kS));
    CHECK(l.Out(true, 10 * kS + CoopBoss::OwnLoads::kOutUs));
    CHECK_FALSE(l.Out(true, 11 * kS + CoopBoss::OwnLoads::kOutUs));

    CHECK_FALSE(l.Keeps(false, true));   // no load of ours
    const auto load = [&] {
        l.Loaded();
        l.Decides();
        CHECK(l.Out(false, 20 * kS));
    };
    load();
    CHECK(l.Keeps(false, true));
    CHECK_FALSE(l.Keeps(false, true));   // once
    load();
    CHECK_FALSE(l.Keeps(false, false));  // in no room
    load();
    CHECK_FALSE(l.Keeps(true, true));    // the host's reset, taken as a guest
    load();
    l.Loaded();                          // a second load in the same window: the first one's fight is not kept
    CHECK_FALSE(l.Keeps(false, true));
    CHECK(l.Out(false, 21 * kS));
    load();
    l.Loaded();
    CHECK(l.Out(false, 22 * kS));
    CHECK(l.Keeps(false, true));         // ... its own fight is
}

TEST_CASE("boss: beaten in our game by its quest: before the death no, from it on yes, anything else unread") {
    for (const CoopBossBeaten::BeatenSet& set : CoopBossBeaten::Sets()) {
        if (set.room >= CoopBoss::Rooms().size()) continue;
        CAPTURE(set.quest_name);
        std::optional<std::uint32_t> step;
        const auto read = [&](std::uint32_t hash) { return hash == set.quest ? step : std::nullopt; };
        CHECK_FALSE(CoopBossBeaten::BeatenInGame(set.room, read).has_value());
        for (const std::uint32_t below : set.below) {
            step = below;
            CHECK(CoopBossBeaten::BeatenInGame(set.room, read) == std::optional<bool>(false));
        }
        step = set.step;
        CHECK(CoopBossBeaten::BeatenInGame(set.room, read) == std::optional<bool>(true));
        step = 1;   // (no step of the quest)
        CHECK_FALSE(CoopBossBeaten::BeatenInGame(set.room, read).has_value());
    }
    CHECK_FALSE(CoopBossBeaten::BeatenInGame(200, [](std::uint32_t) { return std::optional<std::uint32_t>(1); }).has_value());
}

TEST_CASE("boss: shut in while the intro runs says intro_start, then intro_end at its end") {
    Sync a;
    a.Tick(DekuAt(Deku().arrive, false, false, 1), 1 * kS);
    auto out = a.Tick(DekuAt(Deku().arrive, true, false, 1), 2 * kS);
    CHECK_FALSE(Committed(out));
    out = a.Tick(DekuAt(Deku().arrive, true, true, 1), 3 * kS);  // the door shuts in the cutscene
    CHECK(Has(out, proto::BossState::intro_start));
    out = a.Tick(DekuAt(Deku().arrive, true, true, 1), 5 * kS + 1);
    CHECK(States(out) == std::vector{proto::BossState::intro_start});  // the heartbeat
    out = a.Tick(DekuAt(Deku().arrive, false, true, 1), 20 * kS);
    CHECK(Has(out, proto::BossState::intro_end));
    CHECK_FALSE(Has(out, proto::BossState::intro_start));
    CHECK(a.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: a real intro long after an event that was not the intro is the intro, not the death") {
    // Review of issue 148: the rejected event started the 10 s no-intro wait again; the real
    // intro 12 s later came in the no-intro fight and was taken for the boss's death.
    Sync a;
    a.Tick(Alive(Forest().arrive, false, true, 1), 1 * kS);
    a.Tick(Alive(Forest().arrive, true, true, 1), 2 * kS);
    a.Tick(Alive(Forest().arrive, false, true, 1), 3 * kS);  // 1 s: a door, a text
    REQUIRE(a.phase() == Sync::Phase::waiting);
    a.Tick(Alive(Forest().arrive, false, true, 1), 14 * kS);  // no intro for 10 s
    REQUIRE(a.phase() == Sync::Phase::fight);
    auto out = a.Tick(Alive(Forest().arrive, true, true, 1), 15 * kS);  // the real intro, 16 s long
    CHECK(a.phase() == Sync::Phase::intro);
    for (std::uint64_t t = 16; t < 31; ++t) {
        out = a.Tick(Alive(Forest().arrive, true, true, 1), t * kS);
        CHECK_FALSE(Has(out, proto::BossState::defeated));
    }
    out = a.Tick(Alive(Forest().arrive, false, true, 1), 31 * kS);
    CHECK(Has(out, proto::BossState::intro_end));  // past the door: the others are moved in
    CHECK_FALSE(Has(out, proto::BossState::defeated));
    CHECK(a.phase() == Sync::Phase::fight);
    // Now the fight's events are the fight's again: the boss gone in one is its death.
    a.Tick(Alive(Forest().arrive, true, true, 1), 50 * kS);
    out = a.Tick(Alive(Forest().arrive, true, false, 1), 52 * kS);
    CHECK(Has(out, proto::BossState::defeated));
}

TEST_CASE("boss: in a no-intro fight nobody is past the door for, the boss dead in an event is its death") {
    Sync a;
    a.Tick(Alive(Forest().arrive, false, true, 1), 1 * kS);
    a.Tick(Alive(Forest().arrive, false, true, 1), 12 * kS);
    REQUIRE(a.phase() == Sync::Phase::fight);
    auto out = a.Tick(Alive(Forest().arrive, true, false, 1), 40 * kS);
    CHECK(Has(out, proto::BossState::defeated));
}

namespace {

// The chat notices of a Tick, as "<player> <text>".
std::vector<std::string> Said(const Actions& a) {
    std::vector<std::string> out;
    for (const auto& n : a.chat) {
        out.push_back(std::to_string(n.player) + " " + n.text);
    }
    return out;
}

} // namespace

TEST_CASE("boss: a player who leaves the beaten boss room is told to those still in it (#50)") {
    Sync s;  // we are player 1, in the room
    const auto here = [] { return At("ForestTemple", Forest().arrive); };
    s.Tick(here(), 1 * kS);
    s.Receive(From(2, Forest(), proto::BossState::intro_end));
    s.Receive(From(2, Forest(), proto::BossState::defeated));
    s.Receive(From(2, Forest(), proto::BossState::left));
    CHECK(s.Tick(here(), 20 * kS).chat.empty());  // waits a second: the group may be leaving together
    CHECK(s.Tick(here(), 20 * kS + kS / 2).chat.empty());
    CHECK(Said(s.Tick(here(), 21 * kS)) == std::vector<std::string>{"2 took the blue warp"});
    CHECK(s.Tick(here(), 22 * kS).chat.empty());
    // Once per player per fight: back in and out again says nothing more.
    s.Receive(From(2, Forest(), proto::BossState::defeated));
    s.Receive(From(2, Forest(), proto::BossState::left));
    CHECK(s.Tick(here(), 23 * kS).chat.empty());
    CHECK(s.Tick(here(), 25 * kS).chat.empty());
}

TEST_CASE("boss: a player past the door who leaves before the win is told as left, and one only near it is not (#50)") {
    Sync s;
    const auto here = [] { return At("ForestTemple", Forest().arrive); };
    s.Tick(here(), 1 * kS);
    s.Receive(From(2, Forest(), proto::BossState::intro_start));
    s.Receive(From(2, Forest(), proto::BossState::left));
    s.Receive(From(3, Forest(), proto::BossState::in_room));  // never past the door
    s.Receive(From(3, Forest(), proto::BossState::left));
    s.Tick(here(), 2 * kS);
    CHECK(Said(s.Tick(here(), 4 * kS)) == std::vector<std::string>{"2 left the boss room"});
    // The boss beaten in our own game: their warp out is a warp.
    s.Receive(From(4, Forest(), proto::BossState::intro_end));
    s.Tick(At("ForestTemple", Forest().arrive, true), 5 * kS);  // our intro
    s.Tick(here(), 20 * kS);                                    // its end: the fight
    REQUIRE(s.phase() == Sync::Phase::fight);
    s.Tick(At("ForestTemple", Forest().arrive, true), 60 * kS);  // our boss's death (outro)
    s.Tick(At("ForestTemple", Forest().arrive, true), 80 * kS);
    s.Tick(here(), 90 * kS);
    s.Tick(here(), 92 * kS + kS / 2);  // decided 2 s after its end, still here (row 149)
    REQUIRE(s.phase() == Sync::Phase::done);
    s.Receive(From(4, Forest(), proto::BossState::left));
    s.Tick(here(), 93 * kS);
    CHECK(Said(s.Tick(here(), 95 * kS)) == std::vector<std::string>{"4 took the blue warp"});
}

TEST_CASE("boss: no leave notice for our own player, a group that leaves together, or after our own warp (#50)") {
    const auto here = [] { return At("ForestTemple", Forest().arrive); };
    {
        Sync s;  // our own BOSS_ROOM back from the server
        s.Tick(here(), 1 * kS);
        s.Receive(From(1, Forest(), proto::BossState::defeated));
        s.Receive(From(1, Forest(), proto::BossState::left));
        s.Tick(here(), 2 * kS);
        CHECK(s.Tick(here(), 4 * kS).chat.empty());
    }
    {
        Sync s;  // they warp, we warp half a second later: nobody left behind
        s.Tick(here(), 1 * kS);
        s.Receive(From(2, Forest(), proto::BossState::defeated));
        s.Receive(From(2, Forest(), proto::BossState::left));
        s.Tick(here(), 10 * kS);
        Local loading;  // the warp's load: nothing is read
        CHECK(s.Tick(loading, 10 * kS + kS / 2).chat.empty());
        CHECK(s.Tick(loading, 12 * kS).chat.empty());
        CHECK(s.Tick(At("DekuTree", Vec{}), 13 * kS).chat.empty());
    }
    {
        Sync s;  // we walk out within the second
        s.Tick(here(), 1 * kS);
        s.Receive(From(2, Forest(), proto::BossState::defeated));
        s.Receive(From(2, Forest(), proto::BossState::left));
        s.Tick(here(), 10 * kS);
        CHECK(s.Tick(At("ForestTemple", kForestEntrance), 10 * kS + kS / 2).chat.empty());
        CHECK(s.Tick(At("ForestTemple", kForestEntrance), 12 * kS).chat.empty());
    }
    {
        Sync s;  // we are not in the room when they leave it
        s.Tick(At("ForestTemple", kForestEntrance), 1 * kS);
        s.Receive(From(2, Forest(), proto::BossState::defeated));
        s.Receive(From(2, Forest(), proto::BossState::left));
        s.Tick(At("ForestTemple", kForestEntrance), 2 * kS);
        CHECK(s.Tick(here(), 4 * kS).chat.empty());
    }
}

namespace {
Local Dead(Vec p, bool event, std::optional<bool> alive, bool dead) {
    Local l = Alive(p, event, alive);
    l.boss_alive = alive;
    l.boss_hurt = true;  // the boss has lost life: the long-event guess would apply
    l.link_dead = dead;
    return l;
}
} // namespace

TEST_CASE("boss: a Game Over in the fight is never the boss's death (boss-gameover-b)") {
    // hs-boss-full 20261115-122137: A's Link died with Gohma at 17 of 21; the Game Over ran
    // over 15 s and was sent to the group as the boss beaten.
    Sync s;
    ToFight(s);
    auto a = s.Tick(Dead(Forest().arrive, true, true, true), 30 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::fight);
    for (std::uint64_t t = 31; t <= 70; t += 3) {
        a = s.Tick(Dead(Forest().arrive, true, true, true), t * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        CHECK_FALSE(a.beaten_here);
    }
    // The fight goes on for the others: the heartbeat says so.
    CHECK(Has(a, proto::BossState::intro_end));
    // The boss's life unread during the Game Over is no death either.
    a = s.Tick(Dead(Forest().arrive, false, std::nullopt, true), 71 * kS);
    a = s.Tick(Dead(Forest().arrive, true, std::nullopt, true), 72 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
}

TEST_CASE("boss: Link's death read after the event began takes back the waiting (boss-gameover-b)") {
    Sync s;
    ToFight(s);
    s.Tick(Dead(Forest().arrive, true, true, false), 30 * kS);
    REQUIRE(s.phase() == Sync::Phase::outro);
    auto a = s.Tick(Dead(Forest().arrive, true, true, true), 31 * kS);
    CHECK(s.phase() == Sync::Phase::fight);
    a = s.Tick(Dead(Forest().arrive, true, true, true), 50 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    a = s.Tick(Dead(Forest().arrive, false, true, true), 51 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::fight);
}

TEST_CASE("boss: after a continue the fight and its win count again (boss-gameover-b)") {
    Sync s;
    ToFight(s);
    s.Tick(Dead(Forest().arrive, true, true, true), 30 * kS);
    // The continue: out of the room (a reload), then back in, Link up.
    auto a = s.Tick(Dead(kForestEntrance, false, true, false), 50 * kS);
    CHECK(Has(a, proto::BossState::left));
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    // Another game kept fighting: nothing was beaten, so we are pulled back.
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    a = s.Tick(Dead(kForestEntrance, false, true, false), 51 * kS);
    CHECK(a.pull);
    // Back in, the fight is on; Link up in the same room after a death counts again too.
    Sync t;
    ToFight(t);
    t.Tick(Dead(Forest().arrive, true, true, true), 30 * kS);
    a = t.Tick(Dead(Forest().arrive, false, true, false), 40 * kS);
    CHECK(t.phase() == Sync::Phase::fight);
    // The real win: the boss read gone in an event.
    t.Tick(Dead(Forest().arrive, true, true, false), 60 * kS);
    a = t.Tick(Dead(Forest().arrive, true, false, false), 62 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(a.beaten_here);
}

TEST_CASE("boss: the boss read at life 0 while our Link is dead is still its death (boss-gameover-b)") {
    auto read_dead = [](Local l) {
        l.boss_read_dead = true;
        return l;
    };
    Sync s;
    ToFight(s);
    s.Tick(Dead(Forest().arrive, true, true, false), 30 * kS);
    auto a = s.Tick(read_dead(Dead(Forest().arrive, true, false, true)), 31 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(a.beaten_here);
    Sync t;
    ToFight(t);
    a = t.Tick(read_dead(Dead(Forest().arrive, true, false, true)), 30 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(a.beaten_here);
}

TEST_CASE("boss: the boss gone at our Game Over with no reading at life 0 is not its death (row 149, run 072018)") {
    // kd-twist run 20261120-072018: A's Link died in King Dodongo's fight, untouched; the Game Over took the scene
    // down, KD read gone without a body at life 0, and the group was told he was beaten (B: 'boss beaten in another
    // game', its fight over while KD lived).
    auto unread = [](Local l) {  // gone from the walk, never read at life 0
        l.boss_read_dead = false;
        return l;
    };
    for (const bool waiting_first : {false, true}) {
        Sync s;
        ToFight(s);
        if (waiting_first) {  // an event of the fight began first (the outro wait), then the Game Over
            s.Tick(Dead(Forest().arrive, true, true, false), 30 * kS);
            REQUIRE(s.phase() == Sync::Phase::outro);
        }
        auto a = s.Tick(unread(Dead(Forest().arrive, true, false, true)), 31 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        CHECK_FALSE(a.beaten_here);
        CHECK(s.phase() == Sync::Phase::fight);
        for (std::uint64_t t = 32; t <= 60; t += 4) {  // the whole Game Over, the boss still not read
            a = s.Tick(unread(Dead(Forest().arrive, true, false, true)), t * kS);
            CHECK_FALSE(Has(a, proto::BossState::defeated));
            a = s.Tick(Dead(Forest().arrive, true, std::nullopt, true), t * kS + kS);
            CHECK_FALSE(Has(a, proto::BossState::defeated));
        }
        CHECK(s.phase() == Sync::Phase::fight);
    }
    // Alive again, the boss's real death still counts.
    Sync u;
    ToFight(u);
    u.Tick(unread(Dead(Forest().arrive, true, false, true)), 30 * kS);
    u.Tick(Dead(Forest().arrive, false, true, false), 45 * kS);
    REQUIRE(u.phase() == Sync::Phase::fight);
    u.Tick(Dead(Forest().arrive, true, true, false), 60 * kS);
    Local l = Dead(Forest().arrive, true, false, false);
    l.boss_read_dead = true;
    auto a = u.Tick(l, 62 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(a.beaten_here);
}

TEST_CASE("boss: a late joiner is ready once its boss leaves the pre-battle phase, without its intro (boss-copy-b)") {
    CoopBoss::Readiness r;
    // Intro not played, boss unseen or on the ceiling: not ready.
    CHECK_FALSE(r.Step(0, false, std::nullopt));
    CHECK_FALSE(r.Step(0, false, true));
    CHECK_FALSE(r.TakeFoughtNews());
    // The copy follows an owner in the fight (Walk): ready, told once, kept.
    CHECK(r.Step(0, false, false));
    CHECK(r.TakeFoughtNews());
    CHECK_FALSE(r.TakeFoughtNews());
    CHECK(r.Step(0, false, true));          // back on the ceiling for a moment: still ready
    CHECK(r.Step(0, false, std::nullopt));
    // Another room, or out of the room (Reset): starts over.
    CHECK_FALSE(r.Step(1, false, true));
    r.Reset();
    CHECK_FALSE(r.Step(1, false, std::nullopt));
}

TEST_CASE("fix-boss-gohma-intro-0151: readiness holds for one visit, not for the whole scene") {
    // rc-0151-2 (the owner's boss tour): the host fought Gohma, was warped back to the Deku Tree's entrance (the same
    // scene) with her intro's flags put back, and walked in again. Its Readiness still said fought: ready in her
    // ceiling wait, the server gave her to it, and the take-over watch restarted her out of the wait with no intro.
    Sync s;
    CoopBoss::Readiness r;
    const auto step = [&](std::optional<bool> pre_battle) {
        r.Visit(s.Visits());
        return r.Step(static_cast<std::uint8_t>(Forest().index), false, pre_battle);
    };
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);  // in: visit 1
    CHECK_FALSE(step(true));
    CHECK(step(false));  // out of the pre-battle pose: fought, ready
    CHECK(r.TakeFoughtNews());
    const auto in_room = s.Visits();
    s.Tick(At("ForestTemple", kForestEntrance), 2 * kS);  // out to the entrance, same scene
    CHECK(s.Visits() != in_room);
    CHECK_FALSE(step(std::nullopt));  // a new visit: not fought here
    s.Tick(At("ForestTemple", Forest().arrive), 3 * kS);  // in again
    CHECK_FALSE(step(true));  // the boss back in its pre-battle wait, the intro not played: not ready
    CHECK_FALSE(step(true));
    CHECK(step(false));  // this visit's own fight: ready again
    // The same visit: no reset (kept while the visit lasts).
    CHECK(step(true));
}

TEST_CASE("boss: never ready while our game plays the intro, whatever the flag says (row 244)") {
    // piscesgamer97 0.11.9, public lobby: a player who skipped the intro fought a King Dodongo held in his pit by an
    // owner still watching it. A save that saw the intro before (or a game asked to play it again with the others)
    // has HavePlayedEvent set already: by the flag alone, ready in the middle of the intro.
    CoopBoss::Readiness r;
    CHECK_FALSE(r.Step(1, true, std::nullopt, true));
    CHECK_FALSE(r.Step(1, true, false, true));
    CHECK(r.Step(1, true, false, false));  // the intro is over: ready by the flag again
    // Gohma's intro animations leave her pre-battle pose: in the intro that is no fight (no latch, no news).
    CoopBoss::Readiness g;
    CHECK_FALSE(g.Step(0, false, true));
    CHECK_FALSE(g.Step(0, false, false, true));
    CHECK_FALSE(g.TakeFoughtNews());
    CHECK(g.Step(0, false, false));  // after the intro, out of the pose: the fight
    CHECK(g.TakeFoughtNews());
    // Seen pre-battle during the intro still counts: out of it in the fight is ready.
    CoopBoss::Readiness h;
    CHECK_FALSE(h.Step(0, false, true, true));
    CHECK(h.Step(0, false, false));
    CHECK(h.TakeFoughtNews());
}

TEST_CASE("boss: not ready after the door's cutscene alone while her own Appear is still to come (fix-gohma-intro-twice-0152)") {
    // Owner's test of rc-0152-3: player 2's game was ready after Dm_Deku_BossIn, so the server took Gohma from player 1
    // in the middle of her Appear, and it played twice.
    const auto due = [](CoopBoss::Readiness& r, std::optional<bool> pre_battle, bool hurt = false, bool in_intro = false) {
        return r.Step(0, true, pre_battle, in_intro, hurt, true);
    };
    CoopBoss::Readiness r;
    CHECK_FALSE(due(r, true, false, true));    // the door's cutscene
    CHECK_FALSE(due(r, true));                 // over: she waits on the ceiling
    CHECK_FALSE(due(r, std::nullopt));         // her owner's Appear on our copy (an event's animation)
    CHECK_FALSE(r.TakeFoughtNews());
    CHECK(r.Step(0, true, std::nullopt, false, false, false));  // ours was taken
    // fix-gohma-one-starter-0152: out of her wait says nothing before her Appear: the door's cutscene walks her too.
    CoopBoss::Readiness walked;
    CHECK_FALSE(due(walked, true));
    CHECK_FALSE(due(walked, false));
    CHECK_FALSE(walked.TakeFoughtNews());
    // No Appear ever came here, yet she lost life: her fight is on, and it stays.
    CoopBoss::Readiness hurt;
    CHECK_FALSE(due(hurt, true));
    CHECK(due(hurt, std::nullopt, true));
    CHECK(due(hurt, true));
    // Never seen in that wait: the same.
    CoopBoss::Readiness unseen;
    CHECK_FALSE(due(unseen, std::nullopt));
    CHECK_FALSE(due(unseen, false));
}

TEST_CASE("boss: her door cutscene's own moves make no game ready (fix-gohma-one-starter-0152)") {
    const auto due = [](CoopBoss::Readiness& r, std::optional<bool> pre_battle, bool in_intro = false) {
        return r.Step(0, true, pre_battle, in_intro, false, true);
    };
    // gohma-548b-try1 A: our copy ran its own in our skipped cutscene ('Sleep', 'Walk_Start', 'Wait', 'Walk_Start').
    CoopBoss::Readiness first;
    CHECK_FALSE(due(first, true));
    CHECK_FALSE(due(first, false, true));
    CHECK_FALSE(due(first, false));
    CHECK_FALSE(due(first, false));
    CHECK_FALSE(due(first, true));  // put back into her owner's wait
    // (gohma-548b-try3 B: the same with player 1 first.)
    // gohma-548b-try2 B: our cutscene ended in her wait, then our copy showed her owner's 'Walk_Start'.
    CoopBoss::Readiness second;
    CHECK_FALSE(due(second, true, true));
    CHECK_FALSE(due(second, true));
    CHECK_FALSE(due(second, false));
    // Her Appear taken here: as before, ready once she is out of her wait.
    CHECK(second.Step(0, true, false, false, false, false));
    // A boss that asks no Appear of its own: unchanged.
    CoopBoss::Readiness other;
    CHECK_FALSE(other.Step(3, false, true, false, false, false));
    CHECK(other.Step(3, false, false, false, false, false));
}

TEST_CASE("boss: our game is in the intro from its first event in the room to just after it (row 244)") {
    Sync s;
    CHECK_FALSE(s.InIntro(true, 0));  // not in a boss room
    s.Tick(At("ForestTemple", Forest().arrive), 1 * kS);
    CHECK_FALSE(s.InIntro(false, 1 * kS));
    CHECK(s.InIntro(true, 1 * kS));  // waiting: this event is the intro at the next tick
    s.Tick(At("ForestTemple", Forest().arrive, true), 2 * kS);
    REQUIRE(s.phase() == Sync::Phase::intro);
    CHECK(s.InIntro(true, 3 * kS));
    s.Tick(At("ForestTemple", Forest().arrive, false), 20 * kS);
    REQUIRE(s.phase() == Sync::Phase::fight);
    CHECK_FALSE(s.InIntro(false, 21 * kS));
    CHECK(s.InIntro(true, 21 * kS));         // the rest of it (Gohma's own BossAppear)
    CHECK_FALSE(s.InIntro(true, 31 * kS));   // an event later in the fight (a grab, its death): no intro
}

TEST_CASE("boss: never seen pre-battle, a boss is ready by its intro flag only (boss-copy-b)") {
    CoopBoss::Readiness r;
    CHECK_FALSE(r.Step(3, false, false));  // no pre-battle animation known for it: the flag decides
    CHECK_FALSE(r.Step(3, false, false));
    CHECK(r.Step(3, true, false));
    CHECK(r.Step(3, std::nullopt, std::nullopt));  // flag not read: as before, not held back
}

TEST_CASE("boss: a late arrival is ready once its boss has lost life, with no pre-battle animation known (row 164 follow-up)") {
    CoopBoss::Readiness r;
    // King Dodongo (no pre-battle animation known): at full life the flag decides, as before.
    CHECK_FALSE(r.Step(1, false, false, false, false));
    CHECK_FALSE(r.Step(1, false, false, false, std::nullopt));
    CHECK_FALSE(r.TakeFoughtNews());
    // Life below its maximum: the fight is on, our copy follows it: ready, told once, kept.
    CHECK(r.Step(1, false, false, false, true));
    CHECK(r.TakeFoughtNews());
    CHECK_FALSE(r.TakeFoughtNews());
    CHECK(r.Step(1, false, false, false, false));  // a refill for its next phase: still ready
    // Another room starts over.
    CHECK_FALSE(r.Step(2, false, false, false, false));
}

TEST_CASE("boss: the boss gone with no reading at life 0 in an event is decided when it ends in the room (row 149)") {
    // kd-twist run 20261120-074938: B was downed in King Dodongo's fight; co-op's respawn took it to the dungeon's
    // entrance through the game's map change event. That event, with KD unloaded by it, was taken for his death.
    auto unread_gone = [](Vec p, bool event) {
        Local l = Alive(p, event, false);
        l.boss_read_dead = false;  // gone from the walk, never read at life 0
        return l;
    };
    {
        Sync s;  // the map change: we leave the room before it ends here
        ToFight(s);
        auto a = s.Tick(unread_gone(Forest().arrive, true), 30 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        CHECK(s.phase() == Sync::Phase::outro);
        a = s.Tick(unread_gone(Forest().arrive, true), 31 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(Alive(kForestEntrance, true, std::nullopt), 33 * kS);  // arrived at the entrance, its event
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        CHECK(Has(a, proto::BossState::left));
        a = s.Tick(Alive(kForestEntrance, false, std::nullopt), 36 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
    }
    {
        Sync s;  // the death with no reading: the event ends, we stay, the boss stays gone: the old guess
        ToFight(s);
        s.Tick(unread_gone(Forest().arrive, true), 30 * kS);
        auto a = s.Tick(unread_gone(Forest().arrive, true), 40 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(unread_gone(Forest().arrive, false), 41 * kS);  // ended
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(unread_gone(Forest().arrive, false), 42 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(unread_gone(Forest().arrive, false), 43 * kS + kS / 2);
        CHECK(Has(a, proto::BossState::defeated));
        CHECK_FALSE(a.beaten_here);  // a guess, never a proof
        CHECK(s.phase() == Sync::Phase::done);
    }
    {
        Sync s;  // read at life 0 meanwhile: its death, proven
        ToFight(s);
        s.Tick(unread_gone(Forest().arrive, true), 30 * kS);
        auto a = s.Tick(Alive(Forest().arrive, true, false), 32 * kS);
        CHECK(Has(a, proto::BossState::defeated));
        CHECK(a.beaten_here);
    }
    {
        Sync s;  // seen again: the fight goes on
        ToFight(s);
        s.Tick(unread_gone(Forest().arrive, true), 30 * kS);
        s.Tick(Alive(Forest().arrive, false, true), 32 * kS);
        CHECK(s.phase() == Sync::Phase::fight);
    }
}

TEST_CASE("boss: the boss lost in an event that began with it alive, or never read, waits for the event's end here (review of 0cda04cf)") {
    // A respawn's, song warp's or Farore's map change unloads the boss a few frames after its event began.
    auto unread_gone = [](Vec p, bool event) {
        Local l = Alive(p, event, false);
        l.boss_read_dead = false;
        return l;
    };
    // 1. Alive at the rise, gone in the event, then the room is left: no 'beaten'.
    {
        Sync s;
        ToFight(s);
        auto a = s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
        REQUIRE(s.phase() == Sync::Phase::outro);
        a = s.Tick(unread_gone(Forest().arrive, true), 30 * kS + kS / 10);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(Alive(kForestEntrance, true, std::nullopt), 33 * kS);
        CHECK(Has(a, proto::BossState::left));
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(Alive(kForestEntrance, false, std::nullopt), 40 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
    }
    // 2. The same, but the event ends in the room with the boss still gone: the guess, 2 s after.
    {
        Sync s;
        ToFight(s);
        s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
        auto a = s.Tick(unread_gone(Forest().arrive, true), 31 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(unread_gone(Forest().arrive, false), 35 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(unread_gone(Forest().arrive, false), 37 * kS + kS / 2);
        CHECK(Has(a, proto::BossState::defeated));
        CHECK_FALSE(a.beaten_here);
    }
    // 3. Read at life 0 in that event: its death, at once and proven.
    {
        Sync s;
        ToFight(s);
        s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
        auto a = s.Tick(Alive(Forest().arrive, true, false), 31 * kS);
        CHECK(Has(a, proto::BossState::defeated));
        CHECK(a.beaten_here);
    }
    // 4. Not read at the rise, then the room is left: no 'beaten'.
    {
        Sync s;
        ToFight(s);
        auto a = s.Tick(Alive(Forest().arrive, true, std::nullopt), 30 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(Alive(kForestEntrance, false, std::nullopt), 33 * kS);
        CHECK(Has(a, proto::BossState::left));
        CHECK_FALSE(Has(a, proto::BossState::defeated));
    }
    // 5. Alive at the rise, the event ends with the boss unread, then the room is left: no 'beaten'; staying: the guess.
    for (const bool leave : {true, false}) {
        Sync s;
        ToFight(s);
        s.Tick(Alive(Forest().arrive, true, true), 30 * kS);
        auto a = s.Tick(Alive(Forest().arrive, false, std::nullopt), 31 * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        a = s.Tick(leave ? Alive(kForestEntrance, false, std::nullopt) : Alive(Forest().arrive, false, std::nullopt),
                   33 * kS + kS / 2);
        CHECK(Has(a, proto::BossState::defeated) == !leave);
        CHECK_FALSE(a.beaten_here);
    }
}

TEST_CASE("fix-boss-entry-giveup-0143: five failed pulls tell the chat once, a movable Link gets a new round") {
    Sync s;
    std::vector<Actions> all;
    unsigned chat = 0, pulls = 0;
    std::uint64_t t = 1;
    // Round 1: our Link is held (swimming) the whole time: five pulls, then the give-up and its chat line.
    for (; t <= 20; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        Actions a = s.Tick(Held(), t * kS);
        pulls += a.pull ? 1 : 0;
        for (const auto& n : a.chat) {
            ++chat;
            CHECK(n.player == 0);  // our own line, no name before it
            CHECK(n.text == "Could not bring you into the Phantom Ganon fight: walk in through the boss door");
        }
    }
    CHECK(pulls == Sync::kPullTries);
    CHECK(chat == 1);
    // Still held: no new round.
    for (; t <= 30; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        CHECK_FALSE(s.Tick(Held(), t * kS).pull);
    }
    // Movable (out of the water): nothing for the first 2 s, then round 2 begins, named in the log.
    const Local free = At("ForestTemple", kForestEntrance, false, 2);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 31 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 32 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    Actions a = s.Tick(free, 33 * kS);
    REQUIRE(a.pull);
    CHECK(Logged(a, "pull round 2 of 3"));
    CHECK(Logged(a, "moving in (round 2, try 1)"));
    // Rounds 2 and 3 run out; never a fourth round, never a second chat line.
    pulls = 1;
    chat = 0;
    bool last = false;
    for (t = 34; t <= 200; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        Actions b = s.Tick(free, t * kS);
        pulls += b.pull ? 1 : 0;
        chat += static_cast<unsigned>(b.chat.size());
        last = last || Logged(b, "(round 3 of 3); giving up for this fight");
    }
    CHECK(pulls == 2 * Sync::kPullTries);
    CHECK(chat == 0);
    CHECK(last);
}

TEST_CASE("fix-boss-entry-giveup-0143: an event or a load stops the movable wait, the end of the fight forgets all") {
    Sync s;
    std::uint64_t t = 1;
    for (; t <= 20; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        s.Tick(Held(), t * kS);
    }
    // Movable 1.5 s, an event, a load: the 2 s start again each time.
    const Local free = At("ForestTemple", kForestEntrance, false, 2);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 21 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 22 * kS + 500'000).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(At("ForestTemple", kForestEntrance, true, 2), 22 * kS + 600'000).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 23 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(Local{}, 24 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK_FALSE(s.Tick(free, 25 * kS).pull);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(s.Tick(free, 27 * kS).pull);
    // The fight ends (nothing heard for kFightQuietUs): all forgotten. The next fight starts at round 1 and may
    // tell its own give-up.
    s.Tick(free, 40 * kS);
    unsigned chat = 0, pulls = 0;
    for (t = 41; t <= 60; ++t) {
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
        Actions a = s.Tick(Held(), t * kS);
        pulls += a.pull ? 1 : 0;
        chat += static_cast<unsigned>(a.chat.size());
        if (t == 41) CHECK(Logged(a, "moving in (round 1, try 1)"));
    }
    CHECK(pulls == Sync::kPullTries);
    CHECK(chat == 1);
}

TEST_CASE("fix-boss-entry-giveup-0143: a Link in the water, the air, on Epona or downed is not movable") {
    CHECK(CoopBoss::MovableVerb(std::nullopt));  // unread: no reading against it
    CHECK(CoopBoss::MovableVerb(1));             // Walk
    CHECK(CoopBoss::MovableVerb(40));            // Wait
    CHECK_FALSE(CoopBoss::MovableVerb(84));      // Swim
    CHECK_FALSE(CoopBoss::MovableVerb(18));      // WaterDive
    CHECK_FALSE(CoopBoss::MovableVerb(33));      // Fall
    CHECK_FALSE(CoopBoss::MovableVerb(24));      // Ride
    CHECK_FALSE(CoopBoss::MovableVerb(234));     // Crawl (downed)
    CHECK_FALSE(CoopBoss::MovableVerb(70));      // Climb
    CHECK(CoopBoss::BossName(*CoopBoss::RoomOfScene("WaterTemple")) == "Morpha");
}

TEST_CASE("bsc-scenes-fix-close-0144: a defeat heard while we fight ends our fight too, and we say so once") {
    // Our copy dies after its owner's: the owner's defeat comes first. Our BOSS_ROOM defeated tells the server's
    // ledger that the fight ended in our game too (reports 892/896: "missing beaten" from a game that ran the death).
    Sync s;
    ToFight(s);
    s.Receive(From(1, Forest(), proto::BossState::defeated));
    auto a = s.Tick(Alive(Forest().arrive, false, true), 30 * kS);
    CHECK(Has(a, proto::BossState::defeated));
    CHECK(s.phase() == Sync::Phase::done);
    a = s.Tick(Alive(Forest().arrive, false, true), 40 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    CHECK_FALSE(a.beaten_here);  // no death of ours is claimed
}

TEST_CASE("boss: with boss pull-in off we are never pulled in, and it is said once (build-sync-net-lanes-0144 P2)") {
    Sync s;
    s.SetPullIn(false);
    s.Tick(Held(), 1 * kS);
    s.Receive(From(1, Forest(), proto::BossState::intro_end));
    auto a = s.Tick(Held(), 2 * kS);
    CHECK_FALSE(a.pull);
    const auto said = [](const auto& out) {
        return std::count_if(out.log.begin(), out.log.end(), [](const std::string& l) {
            return l.find("LICHII_COOP_SYNC_BOSS_PULL=0") != std::string::npos;
        });
    };
    CHECK(said(a) == 1);
    for (int t = 3; t < 40; ++t) {
        const auto b = s.Tick(Held(), static_cast<std::uint64_t>(t) * kS);
        CHECK_FALSE(b.pull);
        CHECK(said(b) == 0);
        s.Receive(From(1, Forest(), proto::BossState::intro_end));
    }
    // On again (the default): pulled as before.
    Sync on;
    on.Tick(Held(), 1 * kS);
    on.Receive(From(1, Forest(), proto::BossState::intro_end));
    CHECK(on.Tick(Held(), 2 * kS).pull);
}

TEST_CASE("boss: T1: Twinrova's merge is a stage change, never her death or a long event, the fused one at 0 is") {
    const CoopBoss::Room& spirit = *CoopBoss::RoomOfScene("SpiritTemple");
    Sync s;
    s.Tick(At("SpiritTemple", spirit.arrive), 1 * kS);
    s.Tick(At("SpiritTemple", spirit.arrive, true), 2 * kS);
    s.Tick(At("SpiritTemple", spirit.arrive, false), 20 * kS);
    REQUIRE(s.phase() == Sync::Phase::fight);
    const auto here = [&](bool event, bool stage, std::optional<bool> alive, bool read_dead) {
        Local l = At("SpiritTemple", spirit.arrive, event);
        l.boss_alive = alive;
        l.boss_hurt = true;
        l.boss_read_dead = read_dead;
        l.stage_scene = stage;
        return l;
    };
    // The merge's event rises a tick before the area rules see our game's ask of it: waiting to see, then the fight.
    auto a = s.Tick(here(true, false, true, false), 60 * kS);
    CHECK(a.beaten_here == nullptr);
    a = s.Tick(here(true, true, true, false), 60 * kS + kS / 10);
    CHECK(s.phase() == Sync::Phase::fight);
    // 60 s of merge with the boss hurt: no guess, no death.
    for (std::uint64_t t = 61; t <= 120; t += 5) {
        a = s.Tick(here(true, true, true, false), t * kS);
        CHECK_FALSE(Has(a, proto::BossState::defeated));
        CHECK(a.beaten_here == nullptr);
    }
    CHECK(s.phase() == Sync::Phase::fight);
    s.Tick(here(false, false, true, false), 121 * kS);
    // Unread when it rose (the walk stale): the gone wait is dropped too once it reads as the stage change.
    s.Tick(here(true, false, std::nullopt, false), 140 * kS);
    a = s.Tick(here(true, true, std::nullopt, false), 140 * kS + kS / 10);
    CHECK(s.phase() == Sync::Phase::fight);
    a = s.Tick(here(false, false, true, false), 150 * kS);
    a = s.Tick(here(false, false, true, false), 170 * kS);
    CHECK_FALSE(Has(a, proto::BossState::defeated));
    // A stage change seen as it rises: the fight goes on at once.
    s.Tick(here(true, true, true, false), 180 * kS);
    CHECK(s.phase() == Sync::Phase::fight);
    s.Tick(here(false, false, true, false), 190 * kS);
    // The fused Twinrova read at life 0: her death, once.
    a = s.Tick(here(true, false, false, true), 200 * kS);
    CHECK(a.beaten_here == &spirit);
    int beaten = a.beaten_here != nullptr ? 1 : 0;
    for (std::uint64_t t = 201; t <= 230; t += 5) {
        beaten += s.Tick(here(true, false, false, true), t * kS).beaten_here != nullptr ? 1 : 0;
    }
    CHECK(beaten == 1);
}

// build-boss-morpha-room-0144 (design-boss-darklink-morpha-0144 A1): Morpha's room is a square (walls at +-20.4 from
// the centre), its walkway's corners up to ~28 m out of the 20 m circle. A Link there "left" and was pulled to an
// island. Now one who was in leaves only through the boss door.
namespace {

const CoopBoss::Room& Morpha() {
    return *CoopBoss::RoomOfScene("WaterTemple");
}

Vec FromMorpha(float dx, float y, float dz) {
    return {Morpha().centre_x + dx, y, Morpha().centre_z + dz};
}

} // namespace

TEST_CASE("boss: A1: a corner of Morpha's square room is still the room for a Link who was in") {
    Sync s;
    s.Tick(At("WaterTemple", FromMorpha(0.0f, 131.4f, 0.0f), false, 2), 1 * kS);
    s.Receive(From(1, Morpha(), proto::BossState::intro_end));
    s.Tick(At("WaterTemple", FromMorpha(0.0f, 131.4f, 0.0f), false, 2), 2 * kS);
    REQUIRE(s.phase() != Sync::Phase::none);
    std::uint64_t t = 3 * kS;
    // A walkway place from the logs (20.5 m out) and the four corners (+-19, +-19: ~26.9 m out).
    const Vec corners[] = {FromMorpha(16.3f, 131.7f, 12.4f), FromMorpha(19.0f, 131.4f, 19.0f),
                           FromMorpha(19.0f, 131.4f, -19.0f), FromMorpha(-19.0f, 131.4f, 19.0f),
                           FromMorpha(-19.0f, 131.4f, -19.0f)};
    bool logged = false;
    for (const Vec& p : corners) {
        REQUIRE_FALSE(CoopBoss::Inside(Morpha(), p));  // outside the circle: the old 'left'
        CHECK(CoopBoss::StillInside(Morpha(), p));
        for (int i = 0; i < 40; ++i, t += kS / 2) {
            const Actions a = s.Tick(At("WaterTemple", p, false, 2), t);
            CHECK_FALSE(Has(a, proto::BossState::left));
            CHECK_FALSE(a.pull);
            logged = logged || std::any_of(a.log.begin(), a.log.end(), [](const std::string& l) {
                         return l.find("still past the door: in the room") != std::string::npos;
                     });
        }
        CHECK(s.phase() != Sync::Phase::none);  // no new visit (a false 'left' starts one at none)
    }
    CHECK(logged);
    s.Receive(From(1, Morpha(), proto::BossState::intro_end));  // player 1 still fights (its heartbeat)
    // Past the boss door (it is at z -71.2, the room on its -z side): left, and pulled back as before.
    const Actions out = s.Tick(At("WaterTemple", Vec{-4.5f, 131.4f, -70.0f}, false, 2), t);
    CHECK(Has(out, proto::BossState::left));
    CHECK(out.pull);
}

TEST_CASE("boss: A1: a Link never in Morpha's room is not in it before the door, and is pulled") {
    Sync s;
    s.Receive(From(1, Morpha(), proto::BossState::intro_end));
    const Actions a = s.Tick(At("WaterTemple", Vec{-4.5f, 131.4f, -66.0f}, false, 2), 1 * kS);
    CHECK(s.phase() == Sync::Phase::none);
    CHECK(a.pull);
    CHECK_FALSE(CoopBoss::StillInside(Morpha(), Vec{-4.5f, 131.4f, -66.0f}));
}

TEST_CASE("boss: A1: King Dodongo's door forward points out of his room: still in or out, by the plane") {
    const CoopBoss::Room& kd = *CoopBoss::RoomOfScene("DodongoCavern");
    // The door at x 10.3 faces -x; the room (centre x 24) is on its +x side.
    CHECK(CoopBoss::StillInside(kd, Vec{24.0f + 30.0f, 80.0f, -63.0f}));   // 30 m out, the room's side
    CHECK_FALSE(CoopBoss::StillInside(kd, Vec{5.0f, 80.0f, -77.9f}));      // behind the door
    CHECK_FALSE(CoopBoss::StillInside(kd, Vec{24.0f + 37.0f, 80.0f, -63.0f}));  // past the grown circle
    CHECK_FALSE(CoopBoss::StillInside(kd, Vec{24.0f + 30.0f, 69.0f - 7.0f, -63.0f}));  // under the grown band
}

TEST_CASE("boss: A1: every room's centre and arrival point are on the room's side of its door") {
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        CAPTURE(room.scene);
        const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room.index);
        REQUIRE(door != nullptr);
        float fx = door->forward_x, fz = door->forward_z;
        if ((room.centre_x - door->x) * fx + (room.centre_z - door->z) * fz < 0.0f) {
            fx = -fx;
            fz = -fz;
        }
        for (std::uint8_t n = 1; n <= 16; ++n) {
            const Vec p = CoopBoss::ArrivalFor(room, n);
            CHECK((p.x - door->x) * fx + (p.z - door->z) * fz > 0.0f);
            CHECK(CoopBoss::StillInside(room, p));
        }
        const Vec centre{room.centre_x, (room.y_low + room.y_high) / 2.0f, room.centre_z};
        CHECK(CoopBoss::StillInside(room, centre));
        // Just out of the door (2 m on its other side): not inside, unless the circle itself takes in that way
        // (King Dodongo's, Jabu-Jabu's, Bongo Bongo's doors are in their circles: entering is the circle, as before).
        const Vec out{door->x - fx * 2.0f, (room.y_low + room.y_high) / 2.0f, door->z - fz * 2.0f};
        CHECK(CoopBoss::StillInside(room, out) == CoopBoss::Inside(room, out));
    }
}

TEST_CASE("boss-fight-reset: the load after our Link's death and the title say left at once") {
    Sync s;
    ToFight(s);
    Local l = Alive(CoopBoss::RoomByIndex(3)->arrive, false, true);
    s.Tick(l, 100'000'000);
    Local load;
    load.self = 2;
    SUBCASE("a load alone says nothing") {
        CHECK_FALSE(Has(s.Tick(load, 100'100'000), proto::BossState::left));
    }
    SUBCASE("Try Again: left, and back inside he is a new visitor") {
        l.link_dead = true;
        CHECK_FALSE(Has(s.Tick(l, 100'100'000), proto::BossState::left));
        CHECK_FALSE(Has(s.Tick(load, 100'200'000), proto::BossState::left));
        CHECK(Has(s.Tick(load, 101'200'000), proto::BossState::left));
        CHECK_FALSE(Has(s.Tick(load, 101'300'000), proto::BossState::left));
        l.link_dead = false;
        CHECK(Has(s.Tick(l, 101'400'000), proto::BossState::in_room));
    }
    SUBCASE("dead, a frame that cannot be read: still in the room") {
        l.link_dead = true;
        s.Tick(l, 100'100'000);
        CHECK_FALSE(Has(s.Tick(load, 100'200'000), proto::BossState::left));
        CHECK_FALSE(Has(s.Tick(l, 100'300'000), proto::BossState::left));
        CHECK_FALSE(Has(s.Tick(load, 102'000'000), proto::BossState::left));
        l.link_dead = false;
        CHECK_FALSE(Has(s.Tick(l, 102'100'000), proto::BossState::left));
    }
    SUBCASE("the title: left once") {
        load.title = true;
        CHECK(Has(s.Tick(load, 100'100'000), proto::BossState::left));
        CHECK_FALSE(Has(s.Tick(load, 100'200'000), proto::BossState::left));
    }
}
