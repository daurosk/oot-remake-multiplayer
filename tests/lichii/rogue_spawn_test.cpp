// Trial of Courage P0 (lichii/hook/coop_rogue_spawn.h; coord reports/design-rogue-hordes.md "Phase 0" step 6 and
// appendix C): PickSpot's rules (near, apart, floor, door, cone first, 15 m, farthest in a cone, none), the learned
// points, the dev command's parse, and the made list (pulse, live cap, bind, give-up after 4 s, Holds, clear, Reset,
// the log lines). Field arena F0 (coord reports/design-rogue-field-arena.md): the parsers, line formats and watches.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_rogue_arena.h"
#include "coop_rogue_spawn.h"

namespace rs = CoopRogueSpawn;
namespace rw = CoopRogueWaves;
using rs::Marker;
using rs::Player;
using rs::Point;

namespace {

Player At(float x, float z, float fx = 0.0f, float fz = 0.0f, bool down = false) {
    Player p;
    p.at = {x, 0.0f, z};
    p.fx = fx;
    p.fz = fz;
    p.down = down;
    return p;
}

std::vector<Marker> Ring(float r, int n) {
    std::vector<Marker> out;
    for (int i = 0; i < n; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
        out.emplace_back(r * std::cos(a), 0.0f, r * std::sin(a));
    }
    return out;
}

const rw::KindRow& Kind(const char* name) {
    const auto* k = rw::FindKind(name);
    REQUIRE(k != nullptr);
    return *k;
}

}  // namespace

TEST_CASE("rogue spawn: PickSpot never within 8 m of a standing player, nor near an enemy or a taken spot") {
    const std::vector<Player> players{At(0, 0)};
    const std::vector<Marker> near{Marker(5, 0, 0), Marker(7.9f, 0, 0)};
    CHECK_FALSE(rs::PickSpot(near, players, {}, 2.0f).has_value());
    const std::vector<Marker> two{Marker(12, 0, 0), Marker(-15, 0, 0)};
    // The 15 m one is best, but an enemy stands 1 m from it: the other.
    const auto spot = rs::PickSpot(two, players, {Point{-15, 0, 1}}, 2.0f);
    REQUIRE(spot);
    CHECK((*spot)[0] == doctest::Approx(12));
    // Both taken: none, the ask waits.
    CHECK_FALSE(rs::PickSpot(two, players, {Point{-15, 0, 1}, Point{12, 0, 0}}, 2.0f).has_value());
    // A downed player is not kept away from.
    const std::vector<Player> downed{At(0, 0), At(12, 1, 0, 0, true)};
    CHECK(rs::PickSpot(two, downed, {Point{-15, 0, 1}}, 2.0f).has_value());
}

TEST_CASE("rogue spawn: PickSpot keeps to the players' floor and a door's own side") {
    const std::vector<Player> players{At(0, 0)};
    std::vector<Marker> up{Marker(15, 3.5f, 0)};
    CHECK_FALSE(rs::PickSpot(up, players, {}, 2.0f).has_value());
    up[0].at[1] = 2.5f;
    CHECK(rs::PickSpot(up, players, {}, 2.0f).has_value());
    // A door's landing facing away from every player (its room is the next one): refused; facing us: taken.
    CHECK_FALSE(rs::PickSpot(std::vector<Marker>{Marker(15, 0, 0, 1, 0)}, players, {}, 2.0f).has_value());
    CHECK(rs::PickSpot(std::vector<Marker>{Marker(15, 0, 0, -1, 0)}, players, {}, 2.0f).has_value());
}

TEST_CASE("rogue spawn: PickSpot takes out of the cones first, then the one nearest 15 m away") {
    // Facing +x: the spot ahead at 15 m is in the cone; the one behind at 20 m is not, so it wins.
    const std::vector<Player> players{At(0, 0, 1, 0)};
    const std::vector<Marker> c{Marker(15, 0, 0), Marker(-20, 0, 0), Marker(0, 0, -11)};
    auto spot = rs::PickSpot(c, players, {}, 2.0f);
    REQUIRE(spot);
    CHECK((*spot)[2] == doctest::Approx(-11));  // out of the cone, |11 - 15| < |20 - 15|
    // Past the cone's 25 m, ahead counts as out of it.
    const std::vector<Marker> far{Marker(30, 0, 0), Marker(-22, 0, 0)};
    spot = rs::PickSpot(far, players, {}, 2.0f);
    REQUIRE(spot);
    CHECK((*spot)[0] == doctest::Approx(-22));  // |22 - 15| < |30 - 15|
    // Ties by candidate order.
    const std::vector<Marker> tie{Marker(0, 0, 15), Marker(0, 0, -15)};
    spot = rs::PickSpot(tie, players, {}, 2.0f);
    REQUIRE(spot);
    CHECK((*spot)[2] == doctest::Approx(15));
}

TEST_CASE("rogue spawn: PickSpot with every spot in a cone takes the farthest, no standing player: none") {
    const std::vector<Player> players{At(0, 0, 1, 0)};
    const std::vector<Marker> ahead{Marker(10, 0, 0), Marker(20, 0, 2), Marker(14, 0, -1)};
    const auto spot = rs::PickSpot(ahead, players, {}, 2.0f);
    REQUIRE(spot);
    CHECK((*spot)[0] == doctest::Approx(20));
    CHECK_FALSE(rs::PickSpot(ahead, std::vector<Player>{At(0, 0, 1, 0, true)}, {}, 2.0f).has_value());
    CHECK_FALSE(rs::PickSpot({}, players, {}, 2.0f).has_value());
}

TEST_CASE("rogue spawn: learned points every 2.5 m, the newest 64, this scene only") {
    rs::Spots spots;
    spots.Learn("A", {0, 0, 0.1f});
    spots.Learn("A", {1, 0, 0});
    spots.Learn("A", {2.4f, 0, 0});
    CHECK(spots.Learned() == 1);
    spots.Learn("A", {2.6f, 0, 0});
    CHECK(spots.Learned() == 2);
    for (int i = 2; i < 100; ++i) {
        spots.Learn("A", {3.0f * static_cast<float>(i), 0, 0});
    }
    CHECK(spots.Learned() == rs::kLearnedMost);
    const auto c = spots.Candidates(std::vector<Marker>{Marker(-1, 0, -1)});
    REQUIRE(c.size() == rs::kLearnedMost + 1);
    CHECK(c.front().at[0] == doctest::Approx(-1));  // the table first
    CHECK(c.back().at[0] == doctest::Approx(3.0f * 99));
    spots.Learn("B", {0, 0, 0.1f});
    CHECK(spots.Learned() == 1);
    spots.Reset();
    CHECK(spots.Learned() == 0);
}

TEST_CASE("rogue spawn: another scene's points are gone at its name, before anything is learned there") {
    rs::Spots spots;
    spots.Learn("KokiriForest_Child", {-46.1f, 118.4f, 15.3f});
    spots.Scene("KokiriForest_Child");
    CHECK(spots.Learned() == 1);
    spots.Scene("BarinadeStage");
    CHECK(spots.Learned() == 0);
    CHECK(spots.Candidates().empty());
}

TEST_CASE("rogue spawn: a place that is no number of this world is no floor (fix-trial-powers-0152)") {
    CoopRogueSpawn::Spots spots;
    const Point wild{-0.6f, 2.47276541e20f, 0.0f};   // (the owner's shrine: "at -0.6 247276541096497250304.0 0.0")
    spots.Learn("BarinadeStage", wild);
    CHECK_FALSE(spots.Watch("BarinadeStage", 1, wild, 1000));
    CHECK_FALSE(spots.Watch("BarinadeStage", 1, wild, 9000));
    CHECK_FALSE(spots.Watch("BarinadeStage", 2, Point{std::nanf(""), 0.0f, 1.0f}, 1000));
    CHECK_FALSE(spots.Watch("BarinadeStage", 2, Point{std::nanf(""), 0.0f, 1.0f}, 9000));
    CHECK(spots.Learned() == 0);
    spots.Learn("BarinadeStage", Point{42.4f, 102.0f, -98.1f});
    CHECK(spots.Learned() == 1);
}

TEST_CASE("rogue spawn: a body that stands at 0 0 0 is not placed yet, and no floor is learned there") {
    rs::Spots spots;
    spots.Learn("BarinadeStage", {0, 0, 0});  // our Link while the arena loads
    CHECK(spots.Learned() == 0);
    spots.Learn("BarinadeStage", {42.41f, 102.01f, -98.14f});
    CHECK(spots.Learned() == 1);
    CHECK_FALSE(spots.Watch("BarinadeStage", 1, Point{0, 0, 0}, 1000));
    CHECK_FALSE(spots.Watch("BarinadeStage", 1, Point{0, 0, 0}, 1500));
    CHECK(spots.Learned() == 1);
    CHECK_FALSE(spots.Watch("BarinadeStage", 1, Point{0, 0, 9}, 1600));  // placed: its steady time starts here
    CHECK(spots.Watch("BarinadeStage", 1, Point{0, 0, 9}, 2000));
}

TEST_CASE("rogue spawn: the dev command") {
    auto c = rs::Parse("/rogue make 8 Moblin");
    REQUIRE(c);
    CHECK(c->kind == rs::Command::Kind::make);
    CHECK(c->count == 8);
    CHECK(c->row == rw::FindKind("Enemy_Moblin"));
    c = rs::Parse("  /ROGUE  make 32 enemy_stalchild ");
    REQUIRE(c);
    CHECK(c->kind == rs::Command::Kind::make);
    CHECK(c->count == 32);
    for (const char* bad : {"/rogue make 0 Moblin", "/rogue make 33 Moblin", "/rogue make x Moblin",
                            "/rogue make 4", "/rogue make 4 Moblin more", "/rogue clear now",
                            "/rogue make 99999999999 Moblin"}) {
        c = rs::Parse(bad);
        REQUIRE(c);
        CHECK(c->kind == rs::Command::Kind::bad);
        CHECK_FALSE(c->error.empty());
    }
    c = rs::Parse("/rogue make 2 Lizalfos");
    REQUIRE(c);
    CHECK(c->kind == rs::Command::Kind::bad);
    CHECK(c->error.find("no kind 'Lizalfos'") != std::string::npos);
    c = rs::Parse("/rogue clear");
    REQUIRE(c);
    CHECK(c->kind == rs::Command::Kind::clear);
    // design-rogue-bosses B0: one mini-boss by name.
    c = rs::Parse("/rogue boss FlareDancer");
    REQUIRE(c);
    CHECK(c->kind == rs::Command::Kind::boss);
    CHECK(c->count == 1);
    CHECK(c->row == &rw::FindBoss("Enemy_MiddleBoss_FlareDancer")->kind);
    for (const char* bad : {"/rogue boss", "/rogue boss Moblin", "/rogue boss FlareDancer 2", "/rogue boss DarkLink"}) {
        c = rs::Parse(bad);
        REQUIRE(c);
        CHECK(c->kind == rs::Command::Kind::bad);
    }
    CHECK(rs::Usage().find("/rogue boss <kind> (Lizalfos, FlareDancer, Poe_Meg, BigOcto, Barinade, Ganondorf)") != std::string::npos);
    // Not ours: the Effect Runner's /rogue lines and plain chat go on.
    CHECK_FALSE(rs::Parse("/rogue effect bomb_bloom 2").has_value());
    CHECK_FALSE(rs::Parse("/rogue").has_value());
    CHECK_FALSE(rs::Parse("hello").has_value());
    CHECK_FALSE(rs::Parse("/roguemake 2 Moblin").has_value());
    // The chat box queues it for the frame.
    CHECK_FALSE(rs::OnChat("hi").has_value());
    CHECK(rs::OnChat("/rogue make 3 Wolfos") == std::optional<std::string>("rogue: making 3 Wolfos"));
    CHECK(rs::CommandsWaiting());
    const auto taken = rs::TakeCommands();
    REQUIRE(taken.size() == 1);
    CHECK(taken[0].count == 3);
    CHECK_FALSE(rs::CommandsWaiting());
    CHECK(rs::TakeCommands().empty());
}

TEST_CASE("rogue spawn: a pulse every 500 ms of at most 4 asks, at spots apart from each other") {
    rs::Spawner s;
    rs::FrameMeter meter;
    const auto& moblin = Kind("Moblin");
    s.Add("Field", moblin, 10, 1000, std::nullopt);
    CHECK(s.Scene("Field", 1000) == 0);
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15, 24);
    CHECK(s.Pulse(1000, spots, players, {}) == 4);
    CHECK(s.Pulse(1200, spots, players, {}) == 0);  // not a pulse yet
    CHECK(s.Pulse(1500, spots, players, {}) == 4);
    CHECK(s.Live(1500) == 8);
    // Every two apart, the second pulse's from the first's asks too (not made yet: in no walk).
    for (std::size_t i = 0; i < s.All().size(); ++i) {
        for (std::size_t j = i + 1; j < s.All().size(); ++j) {
            const auto& a = s.All()[i].position;
            const auto& b = s.All()[j].position;
            CHECK(std::hypot(a[0] - b[0], a[2] - b[2]) >= moblin.apart_m - 1e-3f);
        }
    }
    // No spot left near enough? The rest waits (none asked), and is asked once a spot frees.
    CHECK(s.Pulse(2000, std::vector<Marker>{}, players, {}) == 0);
    CHECK(s.Batches()[0].waiting == 2);
}

TEST_CASE("rogue spawn: never more than 32 live, an ask not bound in 4 s is given up and not live") {
    rs::Spawner s;
    const auto& stal = Kind("Stalchild");
    s.Add("Field", stal, 32, 0, std::nullopt);
    s.Add("Field", stal, 5, 0, std::nullopt);
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15, 40);
    for (std::uint64_t t = 1000; t <= 4500; t += 500) {
        CHECK(s.Pulse(t, spots, players, {}) == 4);
    }
    REQUIRE(s.All().size() == 32);
    // Bind all but the last asked (at 4500).
    std::map<std::uint64_t, std::uint64_t> live;
    std::vector<std::uint64_t> actors;
    for (const auto& m : s.All()) {
        live[m.key] = 0x1000 + m.key;
        actors.push_back(0x1000 + m.key);
    }
    live.erase(s.All().back().key);
    actors.pop_back();
    CHECK(s.Bind(live, 4500).size() == 31);
    CHECK(s.Ours(0x1000 + 1));
    CHECK_FALSE(s.Ours(0));
    // 31 bound + 1 asked within 4 s: the cap holds, nothing more is asked.
    CHECK(s.Live(5000) == 32);
    CHECK(s.Pulse(5000, spots, players, {}) == 0);
    CHECK(s.Holds("Enemy_Stalchild", 5000));  // the unbound one: the walk keeps a fresh Stalchild out of the sync
    CHECK_FALSE(s.Holds("Enemy_Moblin", 5000));
    s.Keep(actors, {}, 4500 + rs::Spawner::kBindWaitMs);
    CHECK(s.All().back().gone);
    CHECK(s.All().back().given_up);
    CHECK_FALSE(s.Holds("Enemy_Stalchild", 8500));
    CHECK(s.Live(8500) == 31);
    // One killed, one gone from the walk: neither live.
    actors.erase(actors.begin());
    s.Keep(actors, {0x1000 + 2}, 8600);
    CHECK(s.Live(8600) == 29);
    CHECK_FALSE(s.Ours(0x1000 + 1));
}

TEST_CASE("rogue spawn: the physics joints hold a wave of heavy kinds, a dead body counts until it is gone") {
    const auto& like = Kind("LikeLike");
    REQUIRE(CoopJoints::JointCost(like.actor) == 61);
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15, 200);
    const unsigned room = rs::JointRoom("HyruleField_Adult", {}, 0);  // the whole field's own enemies off
    CHECK(room == CoopJoints::kJointBudget - 1445);
    rs::Spawner s;
    s.Add("HyruleField_Adult", like, 32, 0, std::nullopt);
    s.Add("HyruleField_Adult", like, 16, 0, std::nullopt);
    s.SetJointRoom(room);
    std::map<std::uint64_t, std::uint64_t> live;
    std::vector<std::uint64_t> actors;
    const auto bind = [&](std::uint64_t t) {
        for (const auto& m : s.All()) {
            if (m.address == 0 && !m.gone) {
                live[m.key] = 0x1000 + m.key;
                actors.push_back(0x1000 + m.key);
            }
        }
        s.Bind(live, t);
    };
    std::uint64_t t = 1000;
    for (; t <= 20'000; t += 500) {
        s.Pulse(t, spots, players, {});
        bind(t);
        s.Keep(actors, {}, t);
    }
    CHECK(s.Live(t) == room / 61);  // 17, not the 48 of the live cap
    CHECK(s.Joints(t) == room / 61 * 61);
    CHECK(s.Batches()[0].waiting + s.Batches()[1].waiting == 48 - room / 61);
    // One dies: not live, its body still holds its joints, so nothing takes its place ...
    const std::uint64_t dead = actors.front();
    s.Keep(actors, {dead}, t);
    CHECK(s.Live(t) == room / 61 - 1);
    CHECK_FALSE(s.Ours(dead));
    CHECK(s.Holding(dead));
    CHECK(s.Pulse(t += 500, spots, players, {}) == 0);
    // ... until the body is gone from the walk.
    actors.erase(actors.begin());
    s.Keep(actors, {}, t);
    CHECK_FALSE(s.Holding(dead));
    CHECK(s.Pulse(t += 500, spots, players, {}) == 1);
    // A recycled one (ours, asleep far off) holds its joints until its delete is done too; the other players' bodies
    // leave less room.
    bind(t);
    s.SetJointRoom(rs::JointRoom("HyruleField_Adult", {}, 10 * 61));
    CHECK(s.Pulse(t += 500, spots, players, {}) == 0);
    CHECK(rs::JointRoom("HyruleField_Adult", {}, 5000) == 0);
}

TEST_CASE("rogue spawn: no room left never stops a wave, and a dead one's memory used again counts once") {
    const auto& like = Kind("LikeLike");
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15, 200);
    rs::Spawner s;
    s.Add("BarinadeStage", like, 3, 0, std::nullopt);
    s.SetJointRoom(0);  // (other bodies hold it all)
    CHECK(s.Pulse(1000, spots, players, {}) == 1);  // one at a time, never none
    s.Bind({{s.All()[0].key, 0x2000}}, 1100);
    s.Keep({0x2000}, {}, 1100);
    CHECK(s.Pulse(3000, spots, players, {}) == 0);
    s.Keep({0x2000}, {0x2000}, 3100);  // dead, its body never leaves the walk
    CHECK(s.Joints(3100) == 61);
    CHECK(s.Pulse(5000, spots, players, {}) == 1);
    s.Bind({{s.All()[0].key, 0x2000}, {s.All()[1].key, 0x2000}}, 5100);  // the next one stands in its memory
    s.Keep({0x2000}, {}, 5100);
    CHECK(s.Joints(5100) == 61);
    CHECK(s.Live(5100) == 1);
    CHECK(s.Holding(0x2000));
}

TEST_CASE("rogue spawn: a kind with no joints is never held by them, and the arenas leave a full wave its room") {
    rs::Spawner s;
    s.Add("Field", Kind("BabyDodongo"), 4, 0, std::nullopt);
    s.SetJointRoom(0);
    CHECK(s.Pulse(1000, Ring(15, 40), std::vector<Player>{At(0, 0)}, {}) == 4);
    // The field's circle: only what stands within 130 m of it counts, so mixed waves come in as before.
    const auto& row = CoopRogueArena::kRows[3];
    rs::SpotRules circle;
    circle.circle = true;
    circle.centre_x = row.centre_x;
    circle.centre_z = row.centre_z;
    circle.r_m = row.r_m;
    for (const auto scene : {row.scene_child, row.scene_adult}) {
        CAPTURE(std::string(scene));
        const unsigned room = rs::JointRoom(scene, circle, 0);
        MESSAGE("room in the circle: ", room);
        CHECK(room >= rs::kMostLiveField * 41);  // 48 Wolfos
        CHECK(room < CoopJoints::kJointBudget);
    }
    for (std::size_t i = 0; i < 3; ++i) {  // the sealed rooms: 32 of the heaviest wave kind
        CHECK(rs::JointRoom(CoopRogueArena::kRows[i].scene_adult, {}, 0) >= rs::Spawner::kMostLive * 61);
    }
}

TEST_CASE("rogue spawn: clear deletes the bound live ones and forgets, Reset and another scene leave nothing") {
    rs::Spawner s;
    s.Add("Field", Kind("Wolfos"), 3, 0, std::nullopt);
    const std::vector<Player> players{At(0, 0)};
    s.Pulse(1000, Ring(15, 12), players, {});
    std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xA0}, {s.All()[1].key, 0xB0}};
    s.Bind(live, 1100);
    const auto deleted = s.Clear();
    CHECK(deleted == std::vector<std::uint64_t>{0xA0, 0xB0});
    CHECK(s.All().empty());
    CHECK(s.Live(1200) == 0);
    CHECK_FALSE(s.Active());
    // A new ask's key never repeats an old one (the director may still hold it).
    s.Add("Field", Kind("Wolfos"), 1, 2000, std::nullopt);
    s.Pulse(2000, Ring(15, 12), players, {});
    REQUIRE(s.All().size() == 1);
    CHECK(s.All()[0].key == 4);
    CHECK(s.Scene("Temple", 2100) == 1);
    CHECK(s.All().empty());
    CHECK_FALSE(s.Active());
    s.Add("Temple", Kind("Wolfos"), 2, 3000, std::nullopt);
    s.Reset();
    CHECK(s.All().empty());
    CHECK(s.Batches().empty());
    CHECK_FALSE(s.Active());
}

TEST_CASE("rogue spawn: the made line 5 s after the last bind, the alive line 60 s after the first") {
    rs::FrameMeter meter;
    for (std::uint64_t t = 1000; t <= 12'000; t += 20) {
        meter.Note(t);
    }
    CHECK(meter.Mean(1000, 4000) == doctest::Approx(20.0));
    CHECK_FALSE(meter.Mean(200'000, 300'000).has_value());
    rs::Spawner s;
    s.Add("Field", Kind("Gibdo"), 2, 1000, 16.7);
    const std::vector<Player> players{At(0, 0)};
    s.Pulse(1000, Ring(15, 12), players, {});
    std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xA0}};
    s.Bind(live, 2000);
    s.Keep({0xA0}, {}, 6000);  // the other is given up at 6000 (asked at 1000)
    CHECK(s.Says(10'000, meter).empty());  // 5 s after the give-up: 11000
    auto lines = s.Says(11'000, meter);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "rogue: made 1 of 2 kind Gibdo, frame ms before 16.7 after 20.0");
    CHECK(s.Says(12'000, meter).empty());  // once
    lines = s.Says(62'000, meter);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "rogue: kind Gibdo alive 1 of 1 after 60 s");
    CHECK(s.Active());  // (still live)
    s.Keep({}, {}, 63'000);
    CHECK_FALSE(s.Active());
}

TEST_CASE("rogue spawn: a run's entries (P1): asked by pulse, their bind, give-up, death and leaving told by tag") {
    using Ev = rs::Spawner::RunEvent;
    rs::Spawner s;
    const auto* moblin = rw::FindKind("Moblin");
    const auto* stal = rw::FindKind("Stalchild");
    REQUIRE(moblin != nullptr);
    REQUIRE(stal != nullptr);
    s.AddRun("BarinadeStage", *moblin, 11, 0);
    s.AddRun("BarinadeStage", *stal, 12, 0);
    s.AddRun("BarinadeStage", *stal, 13, 0);
    s.AddRun("BarinadeStage", *stal, 14, 0);
    CHECK(s.Active());
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15.0f, 16);
    CHECK(s.Pulse(0, spots, players, {}) == 4);
    REQUIRE(s.All().size() == 4);
    std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xa0}, {s.All()[1].key, 0xb0}, {s.All()[2].key, 0xc0}};
    const auto bound = s.Bind(live, 100);
    CHECK(bound.size() == 3);
    auto ev = s.TakeRunEvents();
    REQUIRE(ev.size() == 3);
    CHECK(ev[0] == Ev{Ev::Kind::bound, 11, 0xa0});
    CHECK(ev[2] == Ev{Ev::Kind::bound, 13, 0xc0});
    CHECK(s.TakeRunEvents().empty());
    const auto run_bound = s.RunBound();
    CHECK(run_bound.size() == 3);
    // 0xa0 died (life 0 in the walk), 0xb0 left the walk, 0xc0 lives; the fourth was never bound: given up at 4 s.
    s.Keep({0xa0, 0xc0}, {0xa0}, rs::Spawner::kBindWaitMs);
    ev = s.TakeRunEvents();
    REQUIRE(ev.size() == 3);
    CHECK(ev[0] == Ev{Ev::Kind::died, 11, 0xa0});
    CHECK(ev[1] == Ev{Ev::Kind::lost, 12, 0xb0});
    CHECK(ev[2] == Ev{Ev::Kind::given_up, 14, 0});
    CHECK(s.Live(rs::Spawner::kBindWaitMs) == 1);
    // No lines of their own (the director says them), even long after.
    rs::FrameMeter meter;
    CHECK(s.Says(10 * rs::Spawner::kAliveCheckMs, meter).empty());
    CHECK(s.Active());   // (0xc0 lives)
    CHECK(s.Clear() == std::vector<std::uint64_t>{0xc0});
    CHECK_FALSE(s.Active());
    CHECK(s.TakeRunEvents().empty());
}

TEST_CASE("fix-rogue-lost-kinds-0152: under the party's pause nothing is asked, a bound one not listed yet is not lost") {
    using Ev = rs::Spawner::RunEvent;
    const auto* dodongo = rw::FindKind("BabyDodongo");
    REQUIRE(dodongo != nullptr);
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15.0f, 16);
    {
        // Before: asked just before the hold, made by the game under it, not on the walk: 'lost' at once (the owner
        // log's "create copy ... is actor ... recycle: ours left our walk alive ... copy deleted", 33 times).
        rs::Spawner s;
        s.AddRun("BarinadeStage", *dodongo, 21, 0);
        s.AddRun("BarinadeStage", *dodongo, 22, 0);
        CHECK(s.Pulse(0, spots, players, {}) == 2);
        s.WorldHeld(true, 100);
        CHECK(s.Held());
        const std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xa0}, {s.All()[1].key, 0xb0}};
        CHECK(s.Bind(live, 100).size() == 2);
        s.TakeRunEvents();
        s.Keep({}, {}, 200);  // (the held game lists neither)
        CHECK(s.TakeRunEvents().empty());
        CHECK(s.Unseen() == 2);
        CHECK(s.Live(200) == 2);
        // Nothing is asked under the hold, however long.
        s.AddRun("BarinadeStage", *dodongo, 23, 200);
        s.WorldHeld(true, 30'000);
        CHECK(s.Pulse(30'000, spots, players, {}) == 0);
        CHECK(s.All().size() == 2);
        // One whose death was said under the hold is dead, never waiting.
        s.Keep({}, {0xb0}, 30'000);
        auto ev = s.TakeRunEvents();
        REQUIRE(ev.size() == 1);
        CHECK(ev[0] == Ev{Ev::Kind::died, 22, 0xb0});
        // Let go: for kHeldGraceMs the first frames may still list it; then it is on the walk and stays ours.
        s.WorldHeld(false, 30'100);
        CHECK(s.Held());
        s.Keep({}, {}, 30'100);
        CHECK(s.TakeRunEvents().empty());
        s.Keep({0xa0}, {}, 30'200);
        CHECK(s.Unseen() == 0);
        s.WorldHeld(false, 30'000 + rs::Spawner::kHeldGraceMs);
        CHECK_FALSE(s.Held());
        CHECK(s.Pulse(40'000, spots, players, {}) == 1);  // (the waiting third is asked again)
        // Once seen, leaving the walk alive is 'lost' as before, held or not.
        s.WorldHeld(true, 41'000);
        s.Keep({}, {}, 41'000);
        ev = s.TakeRunEvents();
        REQUIRE(ev.size() == 1);
        CHECK(ev[0] == Ev{Ev::Kind::lost, 21, 0xa0});
    }
    {
        // Never listed after the hold and its grace: lost, as before (no entry waits for ever).
        rs::Spawner s;
        s.AddRun("BarinadeStage", *dodongo, 31, 0);
        CHECK(s.Pulse(0, spots, players, {}) == 1);
        s.WorldHeld(true, 100);
        const std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xc0}};
        CHECK(s.Bind(live, 100).size() == 1);
        s.TakeRunEvents();
        s.Keep({}, {}, 200);
        CHECK(s.TakeRunEvents().empty());
        s.WorldHeld(false, 100 + rs::Spawner::kHeldGraceMs);
        s.Keep({}, {}, 100 + rs::Spawner::kHeldGraceMs);
        const auto ev = s.TakeRunEvents();
        REQUIRE(ev.size() == 1);
        CHECK(ev[0] == Ev{Ev::Kind::lost, 31, 0xc0});
    }
    {
        // No hold: a bound one not on the walk is lost at once, as before.
        rs::Spawner s;
        s.AddRun("BarinadeStage", *dodongo, 41, 0);
        CHECK(s.Pulse(0, spots, players, {}) == 1);
        const std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xd0}};
        CHECK(s.Bind(live, 100).size() == 1);
        s.TakeRunEvents();
        s.Keep({}, {}, 200);
        const auto ev = s.TakeRunEvents();
        REQUIRE(ev.size() == 1);
        CHECK(ev[0] == Ev{Ev::Kind::lost, 41, 0xd0});
    }
}

TEST_CASE("rogue spawn: the arena table (P1): only an arena's scene, never the filler row") {
    CHECK(rs::ArenaSpots("KokiriForest_Child").empty());
    CHECK(rs::ArenaSpots("").empty());
    for (const char* arena : {"BarinadeStage", "GanondorfStage", "StalfosWeakStage"}) {
        for (const Marker& m : rs::ArenaSpots(arena)) {
            CHECK(std::isfinite(m.at[0]));
        }
    }
}

TEST_CASE("rogue spawn: rca-trial-no-enemies: every arena has floor markers, Barinade's start point finds one in the room") {
    for (const char* arena :
         {"BarinadeStage", "GanondorfStage", "StalfosWeakStage", "HyruleField_Child", "HyruleField_Adult"}) {
        CAPTURE(arena);
        CHECK_FALSE(rs::ArenaSpots(arena).empty());
    }
    CHECK(rs::FieldExits().size() >= 10);
    for (const Marker& m : rs::ArenaSpots("BarinadeStage")) {
        CHECK(m.at[2] < -92.7f);  // the fight room's side of its door: never the corridor
    }
    CHECK(rs::ArenaSpots("BarinadeStage").size() >= 16);  // fix-trial-torch-burns-shield-0153: its walk mesh's too
    // Standing still where the run puts him: a marker in the room, with no learned point at all.
    Player link;
    link.at = {42.41f, 102.01f, -98.14f};
    link.fz = -1.0f;
    const std::vector<Player> players{link};
    const auto spot = rs::PickSpot(rs::ArenaSpots("BarinadeStage"), players, {}, 2.0f);
    REQUIRE(spot.has_value());
    CHECK((*spot)[2] < -92.7f);
}

TEST_CASE("rogue spawn: rca-trial-no-enemies: a run's entries with no spot are counted, the dev command's are not") {
    rs::Spawner s;
    const std::vector<Player> players{At(0, 0)};
    s.AddRun("BarinadeStage", rw::kKinds[0], 1, 0);
    s.AddRun("BarinadeStage", rw::kKinds[0], 2, 0);
    s.Add("BarinadeStage", rw::kKinds[0], 3, 0, std::nullopt);
    CHECK(s.Pulse(1000, {}, players, {}) == 0);
    CHECK(s.Waiting() == 2);
    CHECK(s.Unbound(1000) == 0);
    const auto ring = Ring(15.0f, 12);
    s.Pulse(2000, ring, players, {});
    CHECK(s.Waiting() == 0);
}

// ---- design-rogue-field-arena phase F0 (measure only): the parsers, the line formats and the watches ----

TEST_CASE("rogue field F0: field scenes, the hour, the centre and ring lines") {
    CHECK(rs::IsFieldScene("HyruleField_Child"));
    CHECK(rs::IsFieldScene("HyruleField_Adult"));
    CHECK_FALSE(rs::IsFieldScene("BarinadeStage"));
    CHECK_FALSE(rs::IsFieldScene("Field"));
    CHECK(rs::ParseHour("19") == std::optional<unsigned>(19));
    CHECK(rs::ParseHour(" 0 ") == std::optional<unsigned>(0));
    CHECK(rs::ParseHour("7") == std::optional<unsigned>(7));
    CHECK(rs::ParseHour("23") == std::optional<unsigned>(23));
    CHECK_FALSE(rs::ParseHour("24").has_value());
    CHECK_FALSE(rs::ParseHour("").has_value());
    CHECK_FALSE(rs::ParseHour("-1").has_value());
    CHECK_FALSE(rs::ParseHour("12 30").has_value());
    CHECK_FALSE(rs::ParseHour("noon").has_value());
    CHECK_FALSE(rs::ParseHour("123").has_value());
    CHECK(rs::CentreLine("HyruleField_Child", Point{100.04f, 2.5f, -99.96f}) ==
          "rogue: field centre HyruleField_Child 100.0 2.5 -100.0");
    rs::Spawner::RingFill r;
    r.asked = 4;
    r.made = 3;
    r.waited = 9;
    CHECK(rs::RingLine(r) == "rogue: ring fill asked 4 made 3 waited 9");
}

TEST_CASE("rogue field F0: 48 live in a field scene (F1's top N), 32 elsewhere, each pulse's ring fill taken once") {
    const auto& stal = Kind("Stalchild");
    const std::vector<Player> players{At(0, 0)};
    const auto spots = Ring(15, 40);
    // Each pulse's asks bound at once (bound ones stand in the walk: live until they go).
    const auto fill = [&](rs::Spawner& s) {
        for (std::uint64_t t = 1000; t <= 10'000; t += 500) {
            s.Pulse(t, spots, players, {});
            std::map<std::uint64_t, std::uint64_t> live;
            for (const auto& m : s.All()) {
                live[m.key] = 0x1000 + m.key;
            }
            s.Bind(live, t);
        }
    };
    rs::Spawner field;
    field.Add("HyruleField_Adult", stal, 32, 0, std::nullopt);
    field.Add("HyruleField_Adult", stal, 20, 0, std::nullopt);
    CHECK(field.MostLive() == rs::kMostLiveField);
    CHECK_FALSE(field.TakeRingFill().has_value());  // no pulse yet
    fill(field);
    CHECK(field.Live(10'000) == 48);
    rs::Spawner room;
    room.Add("BarinadeStage", stal, 32, 0, std::nullopt);
    room.Add("BarinadeStage", stal, 20, 0, std::nullopt);
    CHECK(room.MostLive() == rs::Spawner::kMostLive);
    fill(room);
    CHECK(room.Live(10'000) == 32);

    rs::Spawner s;
    s.Add("HyruleField_Child", stal, 6, 0, std::nullopt);
    CHECK(s.Pulse(1000, spots, players, {}) == 4);
    auto ring = s.TakeRingFill();
    REQUIRE(ring);
    CHECK(ring->asked == 4);
    CHECK(ring->made == 0);
    CHECK(ring->waited == 2);
    CHECK_FALSE(s.TakeRingFill().has_value());  // taken once
    std::map<std::uint64_t, std::uint64_t> live;
    for (const auto& m : s.All()) {
        live[m.key] = 0x500 + m.key;
    }
    CHECK(s.Bind(live, 1200).size() == 4);
    CHECK(s.Pulse(1200, spots, players, {}) == 0);  // not a pulse yet: nothing to take
    CHECK_FALSE(s.TakeRingFill().has_value());
    // No spot: nothing asked, the 4 binds since the last pulse counted, 2 still wait.
    CHECK(s.Pulse(1500, std::vector<Marker>{}, players, {}) == 0);
    ring = s.TakeRingFill();
    REQUIRE(ring);
    CHECK(ring->asked == 0);
    CHECK(ring->made == 4);
    CHECK(ring->waited == 2);
}

TEST_CASE("rogue field F0: the field line every 5 s: frame, samples a second, those over the server's 240") {
    rs::FieldWatch w;
    rs::FrameMeter meter;
    for (std::uint64_t t = 1000; t <= 12'000; t += 20) {
        meter.Note(t);
    }
    CHECK_FALSE(w.Step(1000, 0, meter, 0).has_value());    // nothing live: nothing
    CHECK_FALSE(w.Step(1000, 8, meter, 100).has_value());  // the window starts
    CHECK_FALSE(w.Step(5999, 8, meter, 900).has_value());
    auto line = w.Step(6000, 8, meter, 100 + 5 * 100);      // 100 a second
    REQUIRE(line);
    CHECK(*line == "rogue: field live 8 frame ms 20.0 samples/s 100.0 dropped 0");
    line = w.Step(11'000, 48, meter, 600 + 5 * 300);  // 300 a second: 60 a second over 240 for 5 s
    REQUIRE(line);
    CHECK(*line == "rogue: field live 48 frame ms 20.0 samples/s 300.0 dropped 300");
    CHECK_FALSE(w.Step(12'000, 0, meter, 2100).has_value());   // all gone: the window ends ...
    CHECK_FALSE(w.Step(13'000, 4, meter, 2100).has_value());   // ... and starts again
    CHECK_FALSE(w.Step(17'999, 4, meter, 2100).has_value());
    line = w.Step(18'000, 4, meter, 2100);  // solo: no samples
    REQUIRE(line);
    CHECK(*line == "rogue: field live 4 frame ms - samples/s 0.0 dropped 0");  // (no frame noted in that window)
}

TEST_CASE("rogue field F0: the far check counts awake, asleep and deleted made enemies, never killed ones") {
    std::vector<rs::Spawner::Made> made(6);
    made[0].address = 0x10;  // awake (state 4)
    made[1].address = 0x20;  // asleep (state 6)
    made[2].address = 0x30;  // gone: the game deleted it
    made[2].gone = true;
    made[3].address = 0x40;  // killed: not counted
    made[3].gone = true;
    made[3].died = true;
    made[4].gone = true;     // given up, never bound
    made[4].given_up = true;
    made[5].address = 0x60;  // its state not read: awake
    const std::map<std::uint64_t, std::uint32_t> states{{0x10, 4}, {0x20, 6}};
    const auto c = rs::CountFar(made, states, 6);
    CHECK(c.awake == 2);
    CHECK(c.asleep == 1);
    CHECK(c.gone == 1);
    CHECK(rs::FarLine(c) == "rogue: far check awake 2 asleep 1 gone 1");
}

TEST_CASE("rogue field F0: the far check starts 60 m off, says every 5 s for 60 s, then waits for the next make") {
    rs::FarCheck f;
    CHECK_FALSE(f.Due(Point{500, 0, 0}, 1000));  // not armed
    f.Arm(Point{0, 0, 0});
    f.Arm(Point{40, 0, 0});  // armed already: the first place stays
    CHECK_FALSE(f.Due(Point{59, 30, 0}, 2000));  // flat 59 m (the height is not counted)
    CHECK_FALSE(f.Due(Point{0, 0, 60}, 3000));   // 60 m: starts, no line yet
    CHECK_FALSE(f.Due(Point{0, 0, 0}, 7999));    // (back near: the check goes on)
    int lines = 0;
    for (std::uint64_t t = 8000; t <= 70'000; t += 100) {
        lines += f.Due(Point{0, 0, 80}, t) ? 1 : 0;
    }
    CHECK(lines == 12);
    CHECK_FALSE(f.Armed());
    f.Arm(Point{0, 0, 80});
    CHECK(f.Armed());
    f.Reset();
    CHECK_FALSE(f.Armed());
}

TEST_CASE("rogue field F0: the pull-back's target and its ok or failed line") {
    rs::Spots spots;
    CHECK_FALSE(rs::PullCheck::Target(spots, Point{0, 0, 0}).has_value());
    for (int i = 0; i <= 8; ++i) {
        spots.Learn("HyruleField_Child", Point{static_cast<float>(i) * 3.0f, 0, 0});  // 0, 3, ... 24
    }
    // The newest at least 5 m from Link: Link stands at the newest (24): 18.
    auto to = rs::PullCheck::Target(spots, Point{24, 0, 0});
    REQUIRE(to);
    CHECK((*to)[0] == doctest::Approx(18));
    // Every point within 5 m: the newest.
    rs::Spots one;
    one.Learn("HyruleField_Child", Point{1, 0, 0});
    to = rs::PullCheck::Target(one, Point{0, 0, 0});
    REQUIRE(to);
    CHECK((*to)[0] == doctest::Approx(1));

    rs::PullCheck p;
    CHECK_FALSE(p.Step(Point{0, 0, 0}, 0, "solo").has_value());  // nothing asked
    p.Asked(Point{18, 0, 0}, 1000);
    CHECK(p.Waiting());
    CHECK_FALSE(p.Step(Point{24, 0, 0}, 1100, "solo").has_value());  // not there yet
    CHECK(p.Step(Point{18.5f, 0.5f, 0}, 1300, "solo") == std::optional<std::string>("rogue: edge pull-back solo ok"));
    CHECK_FALSE(p.Waiting());
    p.Asked(Point{18, 0, 0}, 5000);
    const auto failed = p.Step(Point{24, 0, 0}, 7000, "player 2");
    REQUIRE(failed);
    CHECK(failed->starts_with("rogue: edge pull-back player 2 failed (Link at 24.0 0.0 0.0, 6.0 m off"));
    p.Asked(Point{18, 0, 0}, 8000);
    CHECK(p.Step(std::nullopt, 10'000, "solo") ==
          std::optional<std::string>("rogue: edge pull-back solo failed (our Link not read)"));
}

TEST_CASE("rogue field F2: unbound asks stand in the caps, recycle takes a bound run one off the list with no event") {
    const auto& moblin = Kind("Moblin");
    rs::Spawner s;
    s.AddRun("HyruleField_Child", moblin, 21, 0);
    s.AddRun("HyruleField_Child", moblin, 22, 0);
    s.Add("HyruleField_Child", moblin, 1, 0, std::nullopt);   // (a dev command's: never recycled)
    const std::vector<Player> players{At(0, 0)};
    CHECK(s.Pulse(0, Ring(15.0f, 16), players, {}) == 3);
    CHECK(s.Unbound(100) == 3);
    std::map<std::uint64_t, std::uint64_t> live{{s.All()[0].key, 0xa0}, {s.All()[2].key, 0xc0}};
    s.Bind(live, 100);
    (void)s.TakeRunEvents();
    CHECK(s.Unbound(100) == 1);
    CHECK(s.Unbound(rs::Spawner::kBindWaitMs) == 0);   // (given up by then: in no cap)
    CHECK_FALSE(s.Recycle(0xc0).has_value());          // (the dev command's)
    CHECK_FALSE(s.Recycle(0xd0).has_value());
    CHECK(s.Recycle(0xa0) == std::optional<std::uint64_t>{21});
    CHECK_FALSE(s.Ours(0xa0));
    CHECK_FALSE(s.Recycle(0xa0).has_value());          // (once)
    s.Keep({0xc0}, {}, 200);
    CHECK(s.TakeRunEvents().empty());                  // (no lost event for the recycled one)
}

TEST_CASE("rogue field F6: the receive line every 5 s: samples in a second, the rogue ids' among them") {
    CHECK(rs::SamplesInLine(312.0, 160.5) == "rogue: samples in/s 312.0 (rogue 160.5)");
    rs::InWatch w;
    CHECK_FALSE(w.Step(1000, 50, 10).has_value());   // (starts the window)
    CHECK_FALSE(w.Step(1000 + rs::InWatch::kEveryMs - 1, 500, 100).has_value());
    const auto line = w.Step(1000 + rs::InWatch::kEveryMs, 1050, 510);
    REQUIRE(line.has_value());
    CHECK(*line == "rogue: samples in/s 200.0 (rogue 100.0)");
    CHECK_FALSE(w.Step(7000, 10, 0).has_value());    // (a count that went back: a new window)
    w.Reset();
    CHECK_FALSE(w.Step(20000, 10, 0).has_value());
}

// ---- build-trial-spots-0144 (coord reports/rca-trial-no-spot-0144.md "Fix" 1, 2, 6): a run's ladder ----

namespace {

Player LinkAt(float x, float y, float z) {
    Player p;
    p.at = {x, y, z};
    return p;
}

// BarinadeStage's table (coop_rogue_spots.inc) and the learned point under a still Link's feet.
const std::vector<Marker> kBarinade{Marker(41.928f, 102.210f, -94.742f, 0.0f, -1.0f),
                                    Marker(42.268f, 102.017f, -112.102f, -0.0f, 1.0f),
                                    Marker(42.397f, 102.011f, -104.222f, -0.0f, -1.0f),
                                    Marker(42.4f, 101.9f, -98.9f)};
const rs::SpotRules kBarinadeRules{true, false, 3};

}  // namespace

TEST_CASE("build-trial-spots-0144: Barinade, a still Link, the 13 m spot held: the run's ladder finds a near one") {
    const std::vector<Player> players{LinkAt(42.4f, 101.9f, -98.9f)};
    const std::vector<Point> apart{Point{42.27f, 102.02f, -112.10f}};
    // Today's rules (the dev command's): none (game log .57 15470 'wave 4: 0 of 7 made: no spot').
    CHECK_FALSE(rs::PickSpot(kBarinade, players, apart, 2.0f).has_value());
    // Rung 2 (near 4 m, nearest first): the door landing 4.2 m away (its facing is no rule for a table marker).
    rs::Refusals why;
    const auto spot = rs::PickSpot(kBarinade, players, apart, 2.0f, kBarinadeRules, &why);
    REQUIRE(spot);
    CHECK((*spot)[2] == doctest::Approx(-94.742f));
    // That one held too: the 5.3 m marker.
    const auto next = rs::PickSpot(kBarinade, players, {apart[0], *spot}, 2.0f, kBarinadeRules);
    REQUIRE(next);
    CHECK((*next)[2] == doctest::Approx(-104.222f));
    // All three held: none, and why (rung 3: the learned point under his feet near, the three held).
    CHECK_FALSE(rs::PickSpot(kBarinade, players, {apart[0], *spot, *next}, 2.0f, kBarinadeRules, &why).has_value());
    CHECK(why.near == 1);
    CHECK(why.held == 3);
    CHECK(why.holders == std::vector<std::size_t>{1, 0, 2});
    CHECK(rs::RefusalText(why, std::vector<std::uint64_t>{0xa, 0xb}) ==
          "near 1, floor 0, facing 0, held 3 (0xb 0xa 0x0), far 0");
}

TEST_CASE("build-trial-spots-0144: field, a still Link: the hill marker 19 m off (no step rule, no facing in a circle)") {
    const std::vector<Marker> field{Marker(63.238f, 155.888f, 138.997f, -0.0f, -1.0f),
                                    Marker(90.307f, 148.413f, 82.154f, -0.0f, -1.0f),
                                    Marker(93.304f, 148.669f, 85.942f, -0.0f, -1.0f),
                                    Marker(130.717f, 153.256f, 138.720f, -0.0f, -1.0f),
                                    Marker(135.492f, 153.966f, 133.756f, -0.999f, 0.041f),
                                    Marker(-0.04f, 150.7f, 32.16f)};
    const std::vector<Player> players{LinkAt(53.0f, 151.6f, 122.5f)};
    // (game log .57 6056-6078: the three holders on the two far markers and the learned arrival point)
    const std::vector<Point> apart{Point{130.72f, 153.26f, 138.72f}, Point{135.49f, 153.97f, 133.76f},
                                   Point{-0.04f, 150.7f, 32.16f}};
    CHECK_FALSE(rs::PickSpot(field, players, apart, 2.0f).has_value());  // (today: 7420 '0 of 10 made: no spot')
    const auto spot = rs::PickSpot(field, players, apart, 2.0f, rs::SpotRules{true, true, 5});
    REQUIRE(spot);
    CHECK((*spot)[0] == doctest::Approx(63.238f));
    CHECK((*spot)[2] == doctest::Approx(138.997f));
}

TEST_CASE("build-trial-spots-0144: the ladder: 40 m first, then near 4 m, then far, never apart or another floor") {
    const std::vector<Player> players{At(0, 0)};
    const rs::SpotRules run{true, false, 0};
    // Rung 1 takes 15 m over 60 m; with only 60 m: rung 3 (far off).
    const std::vector<Marker> two{Marker(60, 0, 0), Marker(15, 0, 0)};
    CHECK((*rs::PickSpot(two, players, {}, 2.0f, run))[0] == doctest::Approx(15));
    CHECK((*rs::PickSpot(std::vector<Marker>{Marker(60, 0, 0)}, players, {}, 2.0f, run))[0] == doctest::Approx(60));
    // 5 m and 60 m: rung 2 (40 m kept) takes 5 m before rung 3.
    CHECK((*rs::PickSpot(std::vector<Marker>{Marker(60, 0, 0), Marker(5, 0, 0)}, players, {}, 2.0f, run))[0] ==
          doctest::Approx(5));
    // Under 4 m: never.
    CHECK_FALSE(rs::PickSpot(std::vector<Marker>{Marker(3.9f, 0, 0)}, players, {}, 2.0f, run).has_value());
    // apart never relaxed.
    CHECK_FALSE(rs::PickSpot(std::vector<Marker>{Marker(5, 0, 0)}, players, {Point{5, 0, 1}}, 2.0f, run).has_value());
    // A sealed room keeps the floor step; a circle drops it.
    rs::Refusals why;
    const std::vector<Marker> up{Marker(10, 5, 0)};
    CHECK_FALSE(rs::PickSpot(up, players, {}, 2.0f, run, &why).has_value());
    CHECK(why.floor == 1);
    CHECK(rs::PickSpot(up, players, {}, 2.0f, rs::SpotRules{true, true, 0}).has_value());
    // A learned point (not the table) keeps the door rule.
    const std::vector<Marker> door{Marker(15, 0, 0, 1, 0)};
    CHECK_FALSE(rs::PickSpot(door, players, {}, 2.0f, run).has_value());
    CHECK(rs::PickSpot(door, players, {}, 2.0f, rs::SpotRules{true, false, 1}).has_value());
}

TEST_CASE("build-trial-spots-0144: a teammate 3 m from a marker: refused (teammates are players)") {
    const std::vector<Marker> one{Marker(10, 0, 0)};
    const rs::SpotRules run{true, false, 1};
    CHECK(rs::PickSpot(one, std::vector<Player>{At(0, 0)}, {}, 2.0f, run).has_value());
    CHECK_FALSE(rs::PickSpot(one, std::vector<Player>{At(0, 0), At(13, 0)}, {}, 2.0f, run).has_value());
}

TEST_CASE("build-trial-spots-0144: a still Link in Barinade, holders never move until killed: every wave asks > 1") {
    // Each wave: the run's 7 entries; what the pulses ask is made, stands on its make point until the wave's end,
    // then dies. Today 1 a wave (the 13.2 m spot); the ladder: 3.
    const auto asked_per_wave = [](const rs::SpotRules& rules) {
        rs::Spawner s;
        const std::vector<Player> players{LinkAt(42.4f, 101.9f, -98.9f)};
        std::vector<std::size_t> per_wave;
        std::uint64_t now = 1000, tag = 1;
        for (int wave = 0; wave < 3; ++wave) {
            for (int i = 0; i < 7; ++i) {
                s.AddRun("BarinadeStage", Kind("BabyDodongo"), tag++, now);
            }
            std::size_t asked = 0;
            for (int pulse = 0; pulse < 4; ++pulse, now += rs::Spawner::kPulseMs) {
                std::vector<Point> holders;
                for (const auto& m : s.All()) {
                    if (!m.gone) holders.push_back(m.position);
                }
                // (holders listed as the walk's enemies; the made list keeps its own asks apart too)
                asked += s.Pulse(now, kBarinade, players, holders, rules);
                std::map<std::uint64_t, std::uint64_t> live;
                for (const auto& m : s.All()) {
                    if (!m.gone) live[m.key] = 0x1000 + m.key;
                }
                s.Bind(live, now);
            }
            per_wave.push_back(asked);
            // The wave's end: every holder killed (and the unasked entries left to the director: forgotten here).
            s.Reset();
        }
        return per_wave;
    };
    CHECK(asked_per_wave({}) == std::vector<std::size_t>{1, 1, 1});
    for (const std::size_t n : asked_per_wave(kBarinadeRules)) {
        CHECK(n > 1);
    }
    // Why, when none is left: the last pulse's refusals.
    rs::Spawner s;
    s.AddRun("BarinadeStage", Kind("BabyDodongo"), 1, 0);
    s.Pulse(0, kBarinade, std::vector<Player>{LinkAt(42.4f, 101.9f, -98.9f)},
            {Point{41.93f, 102.2f, -94.74f}, Point{42.27f, 102.0f, -112.1f}, Point{42.4f, 102.0f, -104.2f}},
            kBarinadeRules, {0x11, 0x22, 0x33});
    CHECK(s.LastRefusals() == "near 1, floor 0, facing 0, held 3 (0x11 0x22 0x33), far 0");
}

TEST_CASE("build-trial-spots-0144 fix 2: a body's steady place is learned, a jump, its make point and a near one not") {
    rs::Spots spots;
    const Point made{0, 0, 0};
    // Ours, 1 m from its make point and steady: not (its make point is a spot already).
    spots.Watch("BarinadeStage", 1, Point{1, 0, 0}, 0, made);
    spots.Watch("BarinadeStage", 1, Point{1, 0, 0}, 400, made);
    CHECK(spots.Learned() == 0);
    // 3 m off, its height jumping (a Tektite's hop): not until it held 300 ms.
    spots.Watch("BarinadeStage", 1, Point{3, 1.0f, 0}, 500, made);
    spots.Watch("BarinadeStage", 1, Point{3, 0.0f, 0}, 600, made);
    spots.Watch("BarinadeStage", 1, Point{3, 0.0f, 0}, 850, made);
    CHECK(spots.Learned() == 0);
    CHECK(spots.Watch("BarinadeStage", 1, Point{3, 0.05f, 0}, 900, made));
    CHECK(spots.Learned() == 1);
    // A roll (no make point) 1 m from that learned point: not; 6 m away: yes.
    spots.Watch("BarinadeStage", 2, Point{4, 0, 0}, 900);
    spots.Watch("BarinadeStage", 2, Point{4, 0, 0}, 1300);
    CHECK(spots.Learned() == 1);
    spots.Watch("BarinadeStage", 3, Point{9, 0, 0}, 1300);
    spots.Watch("BarinadeStage", 3, Point{9, 0, 0}, 1600);
    CHECK(spots.Learned() == 2);
    // A key not watched for 2 s is forgotten (its steady time starts again).
    spots.Watch("BarinadeStage", 4, Point{20, 0, 0}, 1600);
    spots.Watch("BarinadeStage", 4, Point{20, 0, 0}, 1700);
    spots.Watch("BarinadeStage", 5, Point{30, 0, 0}, 4000);
    spots.Watch("BarinadeStage", 4, Point{20, 0, 0}, 4000);
    CHECK(spots.Learned() == 2);
    // Another scene forgets all.
    spots.Watch("GanondorfStage", 6, Point{0, 0, 0}, 5000);
    CHECK(spots.Learned() == 0);
}

TEST_CASE("review-0144-gq: a circle arena's run never picks past its edge, on any rung") {
    // Field circle (100, 100) R 60: a learned point 100 m out (the arrival before the pull-back) and one inside.
    const std::vector<Marker> cands{Marker(-0.04f, 150.0f, 32.16f), Marker(130.7f, 153.3f, 138.7f)};
    const std::vector<Player> players{LinkAt(53.0f, 151.6f, 122.5f)};
    rs::SpotRules rules{true, true, 0};
    // No edge given: rung 3 (kFarM off) takes the far one once the inside one is held.
    const std::vector<Point> held{Point{130.7f, 153.3f, 138.7f}};
    CHECK(rs::PickSpot(cands, players, held, 2.0f, rules).has_value());
    rules.centre_x = 100.0f;
    rules.centre_z = 100.0f;
    rules.r_m = 60.0f;
    rs::Refusals why;
    CHECK_FALSE(rs::PickSpot(cands, players, held, 2.0f, rules, &why).has_value());
    CHECK(why.far == 1);
    CHECK(why.held == 1);
    const auto spot = rs::PickSpot(cands, players, {}, 2.0f, rules);
    REQUIRE(spot);
    CHECK((*spot)[0] == doctest::Approx(130.7f));
}

// ---- fix-trial-spawns-powers-0152 (rc4, BarinadeStage, two players) ----

TEST_CASE("fix-trial-spawns-powers-0152: a still Link is learned once, not again after each point of a teammate") {
    rs::Spots spots;
    const Point ours{49.8f, 101.8f, -105.2f};
    for (int i = 0; i < 40; ++i) {
        spots.Learn("BarinadeStage", ours);
        const Point mate{10.0f, 101.8f, -200.0f + 3.0f * static_cast<float>(i)};
        spots.Watch("BarinadeStage", 2, mate, static_cast<std::uint64_t>(i) * 1000);
        CHECK(spots.Watch("BarinadeStage", 2, mate, static_cast<std::uint64_t>(i) * 1000 + rs::kSteadyMs));
    }
    CHECK(spots.Learned() == 41);  // (before: 64, 32 of them our Link's one place)
    spots.Learn("BarinadeStage", ours);
    CHECK(spots.Points().back() == ours);  // the newest again (the pull-back's target)
}

TEST_CASE("fix-trial-spawns-powers-0152: a wave made for the party goes round every player, not round the maker") {
    // The maker's Link looks at the teammate's side of the room: every spot there is in his cone.
    const std::vector<Player> players{At(0, 0, 1, 0), At(22, 0)};
    std::vector<Marker> room;
    for (int i = 0; i < 8; ++i) {
        room.emplace_back(-12.0f, 0.0f, -14.0f + 4.0f * static_cast<float>(i));  // behind the maker
        room.emplace_back(32.0f, 0.0f, -14.0f + 4.0f * static_cast<float>(i));   // beyond the teammate
    }
    rs::SpotRules rules{true, false, room.size()};
    const auto shares = [&](const rs::SpotRules& r) {
        std::vector<Point> taken;
        std::pair<int, int> n{0, 0};
        for (int i = 0; i < 8; ++i) {
            const auto spot = rs::PickSpot(room, players, taken, 2.0f, r);
            REQUIRE(spot);
            taken.push_back(*spot);
            ++((*spot)[0] < 0 ? n.first : n.second);
        }
        return n;
    };
    CHECK(shares(rules).second < 4);  // (before)
    rules.each_player = true;
    CHECK(shares(rules) == std::pair<int, int>{4, 4});
    // A player with no spot of theirs left: the others' are taken, the wave never waits for it.
    const std::vector<Marker> one_side{Marker(-12, 0, 0), Marker(-12, 0, 4)};
    CHECK(rs::PickSpot(one_side, players, {Point{-12, 0, 0}}, 2.0f, rules).has_value());
}

TEST_CASE("fix-trial-spawns-powers-0152: a kind that waits under the ground gets the nearest allowed spot") {
    CHECK(rw::FindKind("Enemy_BabyDodongo")->buried);
    const std::vector<Player> players{At(0, 0, 1, 0)};
    const std::vector<Marker> c{Marker(-15, 0, 0), Marker(9, 0, 0), Marker(5, 0, 0)};
    rs::SpotRules rules{true, false, c.size()};
    CHECK((*rs::PickSpot(c, players, {}, 2.0f, rules))[0] == doctest::Approx(-15));
    rules.buried = true;
    CHECK((*rs::PickSpot(c, players, {}, 2.0f, rules))[0] == doctest::Approx(9));  // (never under 8 m while there is one)
    // The Spawner sets it from the ask's own kind.
    rs::Spawner s;
    s.Add("Field", *rw::FindKind("Enemy_BabyDodongo"), 1, 0, std::nullopt);
    REQUIRE(s.Pulse(1000, c, players, {}, rs::SpotRules{true, false, c.size()}) == 1);
    CHECK(s.All()[0].position[0] == doctest::Approx(9));
}
