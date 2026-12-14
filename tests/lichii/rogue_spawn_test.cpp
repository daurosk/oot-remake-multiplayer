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
    spots.Learn("A", {0, 0, 0});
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
    spots.Learn("B", {0, 0, 0});
    CHECK(spots.Learned() == 1);
    spots.Reset();
    CHECK(spots.Learned() == 0);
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

TEST_CASE("rogue spawn: the arena table (P1): only an arena's scene, never the filler row") {
    CHECK(rs::ArenaSpots("KokiriForest_Child").empty());
    CHECK(rs::ArenaSpots("").empty());
    for (const char* arena : {"BarinadeStage", "GanondorfStage", "StalfosWeakStage"}) {
        for (const Marker& m : rs::ArenaSpots(arena)) {
            CHECK(std::isfinite(m.at[0]));
        }
    }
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
