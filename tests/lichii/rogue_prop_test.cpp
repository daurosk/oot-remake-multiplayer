// SPDX-License-Identifier: GPL-3.0-or-later
// design-trial-six-merge-0153 section 3 (lichii/hook/coop_rogue_prop.h, coop_rogue_prop_game.h): the props of a Trial run:
// their ids, places and list, who may have them, the arena probe, the hand test's lines, and the objects sync that shares
// a chest and a pot.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/spawn_guard.hpp"
#include "coop_objects_sync.h"
#include "coop_rogue_prop.h"
#include "coop_rogue_prop_game.h"

namespace rp = CoopRogueProp;
namespace rg = CoopRoguePropGame;
namespace proto = coop::protocol;
using rp::Event;
using rp::Kind;
using rp::Marker;
using rp::Mode;
using rp::Point;
using Sync = CoopObjects::Sync;

namespace {

// A game that makes what the director is asked for on the next walk, and deletes what it is told to.
struct Game {
    rg::Props props;
    rg::Walk walk;
    std::map<std::uint64_t, std::uint64_t> made;     // our key to its actor, not let go of yet
    std::map<std::uint64_t, std::string> actors;
    std::map<std::uint64_t, Point> places;
    std::map<std::uint64_t, std::string> poses;
    std::set<std::string> refuses;                   // actors this scene cannot make
    std::set<std::uint64_t> lit;
    std::vector<std::string> lines, notices;
    std::vector<rg::Out::Share> shared;
    std::uint64_t next = 0x1000;

    Game() {
        walk.scene = "GanondorfStage";
        walk.link = CoopRogueSpawn::Player{};
        walk.link->fz = 1.0f;
        walk.link_actor = 1;
        walk.floor = {Marker(0, 0, 10), Marker(0, 0, -20), Marker(12, 0, 0)};
        walk.animation = [this](std::uint64_t a) -> std::optional<std::string> {
            const auto it = poses.find(a);
            return it == poses.end() ? std::nullopt : std::optional(it->second);
        };
        walk.life = [](std::uint64_t) -> std::optional<std::int32_t> { return 12; };
        walk.place = [this](std::uint64_t a) -> std::optional<Point> {
            const auto it = places.find(a);
            return it == places.end() ? std::nullopt : std::optional(it->second);
        };
        walk.name = [this](std::uint64_t a) { return actors.contains(a) ? actors.at(a) : std::string("?"); };
        walk.burns = [this](std::uint64_t a) -> std::optional<bool> { return lit.contains(a); };
    }
    void Step(std::uint64_t ms = 100) {
        walk.now_ms += ms;
        walk.actors.clear();
        for (const auto& [a, name] : actors) walk.actors.insert(a);
        walk.live = made;
        rg::Out out = props.Step(walk);
        for (const std::uint64_t a : out.doomed) Remove(a);
        std::map<std::uint64_t, std::uint64_t> keep;
        for (const auto& ask : out.asks) {
            if (ask.bound || refuses.contains(ask.actor)) continue;
            const auto it = made.find(ask.key);
            const std::uint64_t a = it != made.end() ? it->second : ++next;
            keep[ask.key] = a;
            actors[a] = ask.actor;
            places[a] = ask.at;
        }
        for (const auto& [key, a] : made) {  // a withdrawn ask: the director deletes what it made for it
            const bool let_go = std::any_of(out.asks.begin(), out.asks.end(),
                                            [&](const auto& ask) { return ask.key == key && ask.bound; });
            if (!keep.contains(key) && !let_go) Remove(a);
        }
        made = keep;
        lit = {out.lit.begin(), out.lit.end()};
        lines.insert(lines.end(), out.lines.begin(), out.lines.end());
        notices.insert(notices.end(), out.notices.begin(), out.notices.end());
        shared.insert(shared.end(), out.share.begin(), out.share.end());
    }
    void Run(int steps, std::uint64_t ms = 100) {
        for (int i = 0; i < steps; ++i) Step(ms);
    }
    void Remove(std::uint64_t a) {
        actors.erase(a);
        places.erase(a);
        poses.erase(a);
    }
    std::size_t Said(const std::string& part) const {
        return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
            return l.find(part) != std::string::npos;
        }));
    }
    std::uint64_t ActorOf(std::string_view name) const {
        for (const auto& [a, n] : actors) {
            if (n == name) return a;
        }
        return 0;
    }
};

}  // namespace

TEST_CASE("rogue prop: the kind rides a made id beside the elite's and the raise's bits") {
    for (const Kind k : {Kind::chest, Kind::pot, Kind::torch}) {
        CHECK(rp::KindOfId(0xffffffffull | rp::KindBits(k)) == k);
        CHECK((rp::KindBits(k) & (Sync::kRogueEliteBit | Sync::kRaisedBit)) == 0);
    }
    CHECK(rp::KindOfId(Sync::kRogueEliteBit | 7) == Kind::none);
    CHECK(rp::KindOfId(Sync::kRaisedBit | 7) == Kind::none);
    CHECK(rp::KindOfActor(rp::kChestBig) == Kind::chest);
    CHECK(rp::KindOfActor("Obj_Pot_A_02") == Kind::none);
}

TEST_CASE("rogue prop: the spawn guard's list is the shared props' names") {
    CHECK(proto::spawn_guard::TrialProps().size() == 3);
    for (const auto name : {rp::kChestSmall, rp::kChestBig, rp::kPot}) {
        CHECK(proto::spawn_guard::IsTrialProp(name));
        CHECK(proto::spawn_guard::KindOf(name, false) == proto::spawn_guard::Kind::trial_prop);
    }
    CHECK_FALSE(proto::spawn_guard::IsTrialProp(rp::kTorch));  // each game's own
}

TEST_CASE("rogue prop: an older game in takes the shared props from everyone") {
    CHECK(rp::PropsAllowed({}));
    const std::vector<std::uint8_t> all{2, 3}, old{2, 1};
    CHECK(rp::PropsAllowed(all));
    CHECK_FALSE(rp::PropsAllowed(old));
}

TEST_CASE("rogue prop: 4 m between props, a chest snaps to a free floor point within 3 m") {
    rp::Places p;
    CHECK(p.Claim({{0, 0, 0}, rp::kApartM, Kind::pot}));
    CHECK_FALSE(p.Claim({{3.9f, 0, 0}, rp::kApartM, Kind::torch}));
    CHECK(p.Free({4.1f, 0, 0}));
    const std::vector<Marker> floor{Marker(3, 0, 0), Marker(4.5f, 0, 0), Marker(-2, 0, 4)};
    const auto free = p.Snap({9, 0, 0}, floor);
    REQUIRE(free);
    CHECK((*free)[0] == 9.0f);  // free itself: where the elite fell
    const auto moved = p.Snap({2, 0, 0}, floor);
    REQUIRE(moved);
    CHECK((*moved)[0] == 4.5f);
    CHECK_FALSE(p.Snap({-1, 0, 0}, floor));  // none free within 3 m
}

TEST_CASE("rogue prop: the spawner's candidates lose the points on a prop, the table's count stays true") {
    std::vector<Marker> c{Marker(0, 0, 0), Marker(5, 0, 0), Marker(5.5f, 0, 0), Marker(20, 0, 0)};
    std::size_t table = 2;
    const std::vector<rp::Taken> taken{{{5, 0, 0.5f}, rp::kApartM, Kind::pot}};
    rp::KeepEnemiesOff(c, table, taken);
    REQUIRE(c.size() == 2);
    CHECK(table == 1);
    CHECK(c[1].at[0] == 20.0f);
}

TEST_CASE("rogue prop: the probe's place is behind our Link before it is far in front") {
    const std::vector<Marker> floor{Marker(0, 0, 20), Marker(0, 0, -5), Marker(0, 0, -9)};
    const auto at = rp::OutOfView(floor, {0, 0, 0}, 0.0f, 1.0f);
    REQUIRE(at);
    CHECK((*at)[2] == -9.0f);
    CHECK_FALSE(rp::OutOfView({}, {0, 0, 0}, 0.0f, 1.0f));
}

TEST_CASE("rogue prop list: caps, the bind, a refusal, leaving by itself and by our delete") {
    rp::List l;
    l.Scene("A");
    CHECK(l.Make(Kind::torch, Mode::shared, rp::kTorch, {}, 0) == 0);  // never shared
    CHECK(l.Make(Kind::pot, Mode::shared, rp::kTorch, {}, 0) == 0);    // no pot's name
    const auto chest = l.Make(Kind::chest, Mode::shared, rp::kChestSmall, {}, 1000);
    REQUIRE(chest != 0);
    CHECK(l.Make(Kind::chest, Mode::shared, rp::kChestBig, {}, 1000) == 0);
    const auto extra = l.Make(Kind::chest, Mode::shared, rp::kChestBig, {}, 1000, true);
    CHECK(extra != 0);
    CHECK(l.Waits(rp::kChestBig));
    CHECK(l.Bind({{chest, 0x10}}).size() == 1);
    l.Keep({0x10}, false, 1100);
    CHECK(l.At(0x10)->seen);
    l.Keep({0x10}, true, 60'000);  // a pause holds the world: the other one's wait stands still
    CHECK(l.Find(extra) != nullptr);
    l.Keep({0x10}, false, 60'000 + rp::List::kBindWaitMs);
    CHECK(l.Find(extra) == nullptr);
    CHECK(l.TakeDeletes(70'000).empty());
    CHECK(l.Delete(chest));
    CHECK(l.TakeDeletes(70'000) == std::vector<std::uint64_t>{0x10});
    CHECK(l.TakeDeletes(70'100).empty());
    CHECK(l.TakeDeletes(70'000 + rp::List::kDeleteAgainMs).size() == 1);  // the game did not take it
    l.Keep({}, false, 73'000);
    l.Keep({}, false, 73'100);
    const auto events = l.TakeEvents();
    REQUIRE(events.size() == 3);
    CHECK(events[1].what == Event::What::refused);
    CHECK(events[2].what == Event::What::deleted);
    CHECK(l.Empty());
    const auto pot = l.Make(Kind::pot, Mode::shared, rp::kPot, {}, 74'000);
    l.Bind({{pot, 0x20}});
    l.Keep({0x20}, false, 74'100);
    l.Keep({}, false, 74'200);  // lifted: off the game's list for one walk
    CHECK(l.TakeEvents().size() == 1);
    l.Keep({0x20}, false, 74'300);
    l.Keep({}, false, 74'400);
    CHECK(l.Find(pot) != nullptr);
    l.Keep({}, false, 74'500);
    REQUIRE(l.Find(pot) == nullptr);
    CHECK(l.TakeEvents().back().what == Event::What::gone);
    CHECK_FALSE(l.Scene("A"));
    l.Make(Kind::pot, Mode::local, rp::kPot, {}, 0);
    CHECK(l.Scene("B"));
    CHECK(l.Empty());
}

TEST_CASE("rogue prop: no run and no command: nothing asked, not busy") {
    Game g;
    g.Run(3);
    CHECK_FALSE(g.props.Busy());
    CHECK(g.lines.empty());
    CHECK(g.actors.empty());
}

TEST_CASE("rogue prop: a run's arrival probes each actor once, out of the sync, and a refused one is off here") {
    Game g;
    g.refuses = {std::string(rp::kChestBig)};
    g.props.Use(Kind::chest);
    g.walk.session = true;
    g.walk.self = 2;
    g.walk.run.owner = false;  // a guest's game tries its own arena too
    g.walk.run.on = true;
    g.walk.run.run_id = 5;
    g.Run(5);
    CHECK(g.lines.empty());  // not in the arena yet
    g.walk.run.in_arena = true;
    g.Step();  // made, not bound yet: the next walk's probe deletes it at once
    REQUIRE(g.ActorOf(rp::kTorch) != 0);
    CHECK(g.props.KeepsFromSync(g.ActorOf(rp::kTorch), rp::kTorch));
    g.Run(303);
    CHECK(g.Said("rogue: prop probe Obj_CandleStick_A_02 GanondorfStage ok") == 1);
    CHECK(g.Said("rogue: prop probe Obj_TBox_A_01 GanondorfStage ok") == 1);
    CHECK(g.Said("rogue: prop probe Obj_TBox_A_02 GanondorfStage refused") == 1);
    CHECK(g.Said("rogue: prop probe Obj_Pot_A_01 GanondorfStage ok") == 1);
    CHECK(g.notices == std::vector<std::string>{"This arena has no treasure chests."});
    CHECK(g.actors.empty());
    CHECK(g.shared.empty());
    CHECK(g.props.TakeEvents().empty());
    CHECK(g.props.Works(rp::kPot) == std::optional(true));
    CHECK(g.props.Works(rp::kChestBig) == std::optional(false));
    g.walk.run.on = false;
    g.Run(2);
    CHECK_FALSE(g.props.Works(rp::kPot).has_value());
    CHECK_FALSE(g.props.Busy());
}

TEST_CASE("rogue prop: only the run's owner makes shared ones, none while an older game is in") {
    Game g;
    g.walk.session = true;
    g.walk.self = 1;
    g.walk.run.on = true;
    g.Step();
    CHECK(g.props.Make(Kind::pot, Mode::shared, rp::kPot, {0, 0, 0}) == 0);  // the versions are not known
    g.props.SetVersions({2, 2});
    const auto pot = g.props.Make(Kind::pot, Mode::shared, rp::kPot, {0, 0, 0});
    REQUIRE(pot != 0);
    CHECK(g.props.Make(Kind::pot, Mode::shared, rp::kPot, {1, 0, 0}) == 0);  // too near the first
    CHECK(g.props.KeepsFromSync(0x999, rp::kPot));                          // may be ours, not bound yet
    g.Run(3);
    REQUIRE(g.shared.size() == 1);
    CHECK(g.shared[0].kind == Kind::pot);
    CHECK_FALSE(g.props.KeepsFromSync(g.shared[0].address, rp::kPot));  // the sync takes it now
    g.props.SetVersions({2, 1});  // an older game came in
    g.Run(3);
    CHECK(g.actors.empty());
    CHECK(g.Said("taken away") == 1);
    g.props.SetVersions({2});
    g.walk.run.owner = false;
    g.Step();
    CHECK(g.props.Make(Kind::pot, Mode::shared, rp::kPot, {0, 0, 0}) == 0);
    CHECK(g.props.Make(Kind::torch, Mode::local, rp::kTorch, {0, 0, 0}) != 0);  // each game's own
}

TEST_CASE("rogue prop: a new owner finds what stands and may delete it, and the run's end takes ours away") {
    Game g;
    g.walk.session = true;
    g.walk.self = 2;
    g.walk.run.on = true;
    g.walk.run.owner = false;
    g.props.SetVersions({2});
    g.actors[0x77] = std::string(rp::kChestSmall);
    g.walk.shared = {{0x77, Kind::chest, std::string(rp::kChestSmall), 9, 1, 2, {5, 0, 5}}};
    g.Step();
    g.walk.run.owner = true;
    g.Step();
    CHECK(g.Said("rogue: prop hand-over: the run is ours, 1 props stand, 1 of them ours") == 1);
    CHECK(g.props.Standing().size() == 1);
    CHECK_FALSE(g.props.Places().Free({5, 0, 6}));
    CHECK_FALSE(g.props.DeleteStanding(0x78));
    CHECK(g.props.DeleteStanding(0x77));
    g.Step();
    CHECK_FALSE(g.actors.contains(0x77));
    g.walk.shared.clear();
    REQUIRE(g.props.Make(Kind::torch, Mode::local, rp::kTorch, {0, 0, 0}) != 0);
    g.Run(3);
    CHECK(g.actors.size() == 1);
    g.walk.run.on = false;
    g.Run(3);
    CHECK(g.actors.empty());
}

TEST_CASE("rogue prop: one handed to us goes with ours at the run's end, and when an older game comes in") {
    for (const bool older : {false, true}) {
        Game g;
        g.walk.session = true;
        g.walk.self = 2;
        g.walk.run.on = true;
        g.props.SetVersions({2});
        g.actors[0x77] = std::string(rp::kPot);
        g.actors[0x78] = std::string(rp::kPot);
        g.walk.shared = {{0x77, Kind::pot, std::string(rp::kPot), 9, 1, 2, {5, 0, 5}},
                         {0x78, Kind::pot, std::string(rp::kPot), 10, 3, 3, {15, 0, 5}}};
        g.Run(2);
        CHECK(g.actors.size() == 2);
        if (older) {
            g.props.SetVersions({2, 1});
        } else {
            g.walk.run.on = false;
        }
        g.Step();
        CHECK_FALSE(g.actors.contains(0x77));
        CHECK(g.actors.contains(0x78));  // another player's to take away
    }
}

TEST_CASE("rogue prop: a pot we delete beside our Link is nobody's break, a broken one keeps its breaker") {
    Game g;
    g.walk.session = true;
    g.walk.self = 1;
    g.walk.run.on = true;
    g.props.SetVersions({2});
    g.Step();
    const auto pot = g.props.Make(Kind::pot, Mode::shared, rp::kPot, {0, 0, 0});
    REQUIRE(pot != 0);
    g.Run(3);
    REQUIRE(g.shared.size() == 1);
    const std::uint64_t address = g.shared[0].address;
    const rg::Gone said{Kind::pot, std::string(rp::kPot), 9, 1, {0, 0, 0}, 1, true, address};
    REQUIRE(g.props.Delete(pot));
    g.Step();
    g.walk.gone = {said};  // the sync's word: gone near our Link
    g.Step();
    auto gone = g.props.TakeGone();
    REQUIRE(gone.size() == 1);
    CHECK_FALSE(gone[0].broken);
    CHECK(gone[0].by == 0);
    g.Step();  // (another at the same address, not deleted by us)
    gone = g.props.TakeGone();
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].broken);
    CHECK(gone[0].by == 1);
}

TEST_CASE("rogue prop: a feature takes its own kind's events, the others' stay for theirs") {
    Game g;
    REQUIRE(g.props.Make(Kind::pot, Mode::shared, rp::kPot, {0, 0, 0}) != 0);
    REQUIRE(g.props.Make(Kind::chest, Mode::shared, rp::kChestSmall, {9, 0, 0}) != 0);
    g.walk.gone = {{Kind::chest, std::string(rp::kChestSmall), 9, 1, {9, 0, 0}, 0, false, 0x90},
                   {Kind::pot, std::string(rp::kPot), 8, 1, {0, 0, 0}, 1, true, 0x80}};
    g.Step();
    g.walk.gone.clear();
    g.Run(3);
    const auto pots = g.props.TakeEvents(Kind::pot);
    REQUIRE(pots.size() == 1);
    CHECK(pots[0].prop.kind == Kind::pot);
    CHECK(g.props.TakeEvents(Kind::pot).empty());
    REQUIRE(g.props.TakeEvents(Kind::chest).size() == 1);
    REQUIRE(g.props.TakeGone(Kind::pot).size() == 1);
    CHECK(g.props.TakeGone().size() == 1);
    CHECK(g.props.LastLook().scene == g.walk.scene);
}

TEST_CASE("rogue prop: an elite's death waits for its feature") {
    Game g;
    g.props.OnEliteDeath({1, 2, 3}, 7, true);
    const auto deaths = g.props.TakeEliteDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0].champion);
    CHECK(deaths[0].at[2] == 3.0f);
    CHECK(g.props.TakeEliteDeaths().empty());
}

TEST_CASE("rogue prop: /trial props, solo: every line the hand test needs, and it cleans up") {
    Game g;
    CHECK_FALSE(g.props.OnChat("/trial start").has_value());
    CHECK_FALSE(g.props.OnChat("/trial propsy").has_value());
    REQUIRE(g.props.OnChat("  /Trial  props ").has_value());
    CHECK(g.props.Busy());
    g.Run(4);
    CHECK(g.actors.size() == 7);
    CHECK(g.shared.empty());  // solo: nobody to tell
    CHECK(g.Said(" made at ") == 7);
    const std::uint64_t torch = g.ActorOf(rp::kTorch);
    g.Run(32);
    CHECK(g.lit.contains(torch));
    CHECK(g.Said("rogue: prop torch lit") == 1);
    CHECK(g.Said("stands at") == 7);
    g.Run(80);
    CHECK_FALSE(g.lit.contains(torch));
    CHECK(g.Said("rogue: prop torch out") == 1);
    // The small chest opened by our Link, an enemy walking on meanwhile.
    const std::uint64_t chest = g.ActorOf(rp::kChestSmall);
    g.places[chest] = {0, 0, 1};
    g.walk.enemies = {{0x50, {0, 0, 0}}};
    g.poses[chest] = "Close";
    g.Step();
    g.poses[chest] = "FrontOpenSmall";
    g.poses[1] = "TBoxOpen";
    g.walk.event = true;
    g.Step();
    g.walk.enemies = {{0x50, {0, 0, 2}}};
    g.Step();
    g.walk.event = false;
    g.Step();
    CHECK(g.Said("plays 'FrontOpenSmall' after 'Close'") == 1);
    CHECK(g.Said("our Link's event took 200 ms; our Link played [TBoxOpen], life 12 to 12; 1 enemies, the farthest "
                 "moved 2.0 m") == 1);
    // A pot broken: no drop of the game's own, then our own pickup beside it.
    g.Remove(g.ActorOf(rp::kPot));
    g.Run(25);
    CHECK(g.Said("broken, it stood") == 1);
    CHECK(g.Said("no drop of the game's own in 2 s") == 1);
    CHECK(g.ActorOf("Obj_Heart") != 0);
    g.Run(150);  // lit and out twice, 27 s from its making
    CHECK(g.Said("rogue: prop torch lit") == 2);
    CHECK(g.Said("rogue: prop torch gone (our delete)") == 1);
    REQUIRE(g.props.OnChat("/trial props clear").has_value());
    g.Run(4);
    CHECK(g.actors.empty());
    CHECK_FALSE(g.props.Busy());
}

TEST_CASE("rogue prop: a pot's own drop is told apart") {
    Game g;
    REQUIRE(g.props.OnChat("/trial props"));
    g.Run(4);
    const std::uint64_t pot = g.ActorOf(rp::kPot);
    const Point at = g.places.at(pot);
    g.Remove(pot);
    g.actors[0x90] = "Obj_Rupee_Green";
    g.places[0x90] = at;
    g.Run(25);
    CHECK(g.Said("the game's own drop came: Obj_Rupee_Green") == 1);
    CHECK(g.Said("no drop of the game's own") == 0);
}

TEST_CASE("rogue prop: /trial props in a session says why it cannot") {
    Game g;
    g.walk.session = true;
    g.walk.self = 2;
    g.walk.run.on = true;
    g.walk.run.owner = false;
    g.props.SetVersions({2});
    REQUIRE(g.props.OnChat("/trial props"));
    g.Step();
    CHECK(g.Said("refused: only the run's host makes them") == 6);
    g.Run(3);
    CHECK(g.actors.size() == 1);  // the torch: each game's own
}
