// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-door-entry-0142 phase 1: a Link whose game has not made the boss goes in by the boss door's own event.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "coop_boss_door.h"
#include "coop_boss_scenes.h"
#include "coop_live_events.h"

namespace proto = coop::protocol;
using CoopBossDoor::Entry;
using CoopBossDoor::Outcome;
using CoopBossScenes::Actions;
using CoopBossScenes::Director;
using CoopBossScenes::Local;
using CoopBossScenes::Request;
using CoopBossScenes::Vec;
using Phase = CoopBossScenes::Director::Phase;

namespace {

constexpr std::uint8_t kBarinade = 2;
const std::string kJabu = "InsideJabuJabuBelly";
const std::string kDoorEvent = "Get_StoneOfWater_BossAppear";
// Barinade's room: centre (42.3, -110.3), radius 21, heights 97 to 118; its door at (41.9, 104.1, -92.7) facing -z.
const Vec kInRoom{42.3f, 100.0f, -110.3f};
const Vec kBeforeDoor{42.3f, 104.0f, -110.3f + 28.0f};  // the room before the door (outside the circle, in the area)
const Vec kFar{42.3f + 80.0f, 100.0f, -110.3f};          // elsewhere in the dungeon

Local At(const Vec& p, std::uint8_t self, bool event = false) {
    Local l;
    l.scene = kJabu;
    l.position = p;
    l.self = self;
    l.event = event;
    return l;
}

// B (player 2) waiting before the door, its game without Barinade, the door on its actor list.
Local Waiting(const Vec& p = kBeforeDoor) {
    Local l = At(p, 2);
    l.boss_made = false;
    l.boss_door = true;
    return l;
}

// A's game started the fight (its intro ended): B's director knows the fight is on.
void FightOn(Director& b) {
    Director a;
    proto::BossScene start = a.Tick(At(kInRoom, 1, true), {Request{"Dm_InsideJabu_Jabu_BossIn", true}}, 1'000'000)
                                 .send.at(0);
    start.player_number = 1;
    b.Receive(start);
    b.Tick(Local{}, {}, 1'100'000);  // loading elsewhere
    b.Receive(proto::BossScene{1, kJabu, kBarinade, proto::BossSceneKind::intro_end, {kInRoom.x, kInRoom.y, kInRoom.z}});
    b.Tick(Local{}, {}, 2'000'000);
    REQUIRE(b.phase(kBarinade) == Phase::fight);
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

} // namespace

TEST_CASE("boss door: Jabu-Jabu's door, its own appear event, stood before it") {
    const CoopLiveEvents::BossDoor* row = CoopBossDoor::RowFor(kBarinade);
    REQUIRE(row != nullptr);
    CHECK(CoopBossDoor::EventOf(*row) == kDoorEvent);
    CHECK(CoopBossDoor::ActorName(kBarinade) == "Obj_InsideJabu_Jabu_SwitchShutter_A_01");
    CHECK(CoopBossDoor::RowFor(0) == nullptr);  // Gohma: placed, made in every game
    for (std::uint8_t r = 0; r < 8; ++r) {
        if (const auto* d = CoopBossDoor::RowFor(r)) {
            CHECK_FALSE(d->appear.empty());  // only event-appear rooms take a door entry
        }
    }
    // Player 1 stands kStandM in front (the -forward side: outside), players 2 and 3 to either side.
    const Vec p1 = CoopBossDoor::StandFor(*row, 1);
    CHECK(p1.x == doctest::Approx(row->x));
    CHECK(p1.z == doctest::Approx(row->z - row->forward_z * CoopBossDoor::kStandM));
    CHECK(p1.z > row->z);  // Jabu-Jabu's door faces -z into the room
    const Vec p2 = CoopBossDoor::StandFor(*row, 2), p3 = CoopBossDoor::StandFor(*row, 3);
    CHECK(p2.z == doctest::Approx(p1.z));
    CHECK(std::abs(p2.x - p1.x) == doctest::Approx(CoopBossDoor::kSideM));
    CHECK((p2.x - p1.x) * (p3.x - p1.x) < 0.0f);
    // The door's event is never the shared played-event path (design section 7).
    for (const auto& place : CoopLiveEvents::Places()) {
        CHECK(place.event != kDoorEvent);
    }
}

TEST_CASE("boss door: the entry's rules") {
    const CoopLiveEvents::BossDoor& row = *CoopBossDoor::RowFor(kBarinade);
    Entry e;
    Entry::In in;
    in.here = true;
    in.free = true;
    in.made = false;
    in.door_found = true;
    const auto start = [&](std::uint64_t t) {
        e = Entry{};
        CHECK(e.Start(row, 1, t).stand);
        CHECK(e.Started());
    };

    SUBCASE("asked once settled and free, taken, then in with the boss: no fallback") {
        start(0);
        in.now_us = 100'000;
        CHECK_FALSE(e.Step(in).ask);  // settling after the move
        in.now_us = 400'000;
        in.free = false;
        CHECK_FALSE(e.Step(in).ask);  // a text box: waits
        in.free = true;
        CHECK(e.Step(in).ask);
        in.now_us = 600'000;
        CHECK_FALSE(e.Step(in).ask);  // no answer yet: no second ask
        in.answer = true;
        in.now_us = 700'000;
        const Entry::Out taken = e.Step(in);
        CHECK(taken.outcome == Outcome::taken);
        CHECK_FALSE(taken.fallback);
        in.answer.reset();
        in.made = true;
        in.now_us = 9'000'000;
        const Entry::Out in_ = e.Step(in);
        CHECK_FALSE(in_.outcome);
        CHECK(e.Over());
        CHECK(e.Asks() == 1);
    }
    SUBCASE("refused: asked again every kAskEveryUs, at most kAsks, then the walk-in fallback") {
        start(0);
        in.now_us = 400'000;
        REQUIRE(e.Step(in).ask);
        std::uint64_t t = 400'000;
        Entry::Out last;
        for (int i = 0; i < 40 && !e.Over(); ++i) {
            t += 100'000;
            in.now_us = t;
            in.answer = false;
            last = e.Step(in);
            in.answer.reset();
            t += CoopBossDoor::kAskEveryUs;
            in.now_us = t;
            if (!e.Over()) {
                last = e.Step(in);
                CHECK(last.ask);
            }
        }
        CHECK(e.Over());
        CHECK(e.Asks() == CoopBossDoor::kAsks);
        CHECK(last.outcome == Outcome::refused);
        CHECK(last.fallback);
    }
    SUBCASE("taken but no boss made after the event: fallback") {
        start(0);
        in.now_us = 400'000;
        REQUIRE(e.Step(in).ask);
        in.answer = true;
        CHECK(e.Step(in).outcome == Outcome::taken);
        in.answer.reset();
        in.now_us = 400'000 + CoopBossDoor::kInsideUs;
        const Entry::Out out = e.Step(in);
        CHECK(out.outcome == Outcome::not_inside);
        CHECK(out.fallback);
    }
    SUBCASE("no request of it seen: timed out, fallback") {
        start(0);
        in.now_us = 400'000;
        REQUIRE(e.Step(in).ask);
        in.now_us = 400'000 + CoopBossDoor::kAnswerUs;
        const Entry::Out out = e.Step(in);
        CHECK(out.outcome == Outcome::timed_out);
        CHECK(out.fallback);
    }
    SUBCASE("the door not on our actor list: not asked, fallback") {
        start(0);
        in.door_found = false;
        in.now_us = 400'000;
        const Entry::Out early = e.Step(in);  // a stale look (room not loaded yet): not given up at once
        CHECK_FALSE(early.ask);
        CHECK_FALSE(early.outcome);
        in.now_us = CoopBossDoor::kFindUs;
        const Entry::Out out = e.Step(in);
        CHECK_FALSE(out.ask);
        CHECK(out.outcome == Outcome::no_door);
        CHECK(out.fallback);
        e = Entry{};
        CHECK(e.Start(row, 1, 0).stand);
        in.door_found.reset();  // never read
        in.now_us = CoopBossDoor::kFindUs;
        CHECK(e.Step(in).outcome == Outcome::no_door);
    }
    SUBCASE("the boss made before an ask (he went in himself): walked in, no fallback") {
        start(0);
        in.made = true;
        in.now_us = 400'000;
        const Entry::Out out = e.Step(in);
        CHECK_FALSE(out.ask);
        CHECK(out.outcome == Outcome::walked_in);
        CHECK_FALSE(out.fallback);
    }
    SUBCASE("left the area: over, nothing asked") {
        start(0);
        in.here = false;
        in.now_us = 400'000;
        const Entry::Out out = e.Step(in);
        CHECK(out.outcome == Outcome::left);
        CHECK_FALSE(out.fallback);
    }
}

TEST_CASE("boss door: B before the door while A fights: stood at the door, its event asked once, taken") {
    Director b;
    FightOn(b);
    Actions out = b.Tick(Waiting(), {}, 3'000'000);
    REQUIRE(out.move_to);
    const Vec stand = CoopBossDoor::StandFor(*CoopBossDoor::RowFor(kBarinade), 2);
    CHECK(out.move_to->z == doctest::Approx(stand.z));
    CHECK_FALSE(out.door_ask);
    CHECK(out.chat.empty());
    CHECK_FALSE(Has(out.log, "not moving in"));
    int asks = 0;
    for (std::uint64_t t = 3'250'000; t <= 6'000'000; t += 250'000) {
        Actions o = b.Tick(Waiting(stand), {}, t);
        CHECK_FALSE(o.move_to);  // stood once; never moved past the door
        asks += o.door_ask ? 1 : 0;
        if (o.door_ask) CHECK(*o.door_ask == kDoorEvent);
    }
    CHECK(asks == 1);
    // Our game takes it: one line naming the outcome and the starter.
    Actions taken = b.Tick(Waiting(stand), {Request{kDoorEvent, true}}, 6'250'000);
    CHECK(Has(taken.door_log, "InsideJabuJabuBelly asked Get_StoneOfWater_BossAppear starter link -> taken"));
    // The door's event made Barinade and asks her intro: skipped as a late one (today's rule), no chat line.
    Local inside = At(kInRoom, 2, true);
    inside.boss_made = true;
    Actions late = b.Tick(inside, {Request{"Dm_InsideJabu_Jabu_BossIn", true}}, 8'000'000);
    CHECK(late.skip);
    CHECK(late.chat.empty());
}

TEST_CASE("boss door: already in the room, or the boss made here: no door entry") {
    Director b;
    FightOn(b);
    Local in_room = Waiting(kInRoom);
    for (std::uint64_t t = 3'000'000; t <= 8'000'000; t += 250'000) {
        Actions o = b.Tick(in_room, {}, t);
        CHECK_FALSE(o.door_ask);
        CHECK_FALSE(o.move_to);
    }
    Director c;
    FightOn(c);
    Local made = Waiting();
    made.boss_made = true;
    Actions o = c.Tick(made, {}, 3'000'000);
    CHECK(o.move_to);  // the arrival move, as before
    CHECK(o.door_log.empty());
    CHECK_FALSE(c.Tick(made, {}, 3'500'000).door_ask);
}

TEST_CASE("boss door: refused every time: today's walk-in line after the asks, once") {
    Director b;
    FightOn(b);
    const Vec stand = CoopBossDoor::StandFor(*CoopBossDoor::RowFor(kBarinade), 2);
    REQUIRE(b.Tick(Waiting(), {}, 3'000'000).move_to);
    int asks = 0, chats = 0;
    bool refused_line = false;
    std::vector<Request> answer;
    for (std::uint64_t t = 3'400'000; t <= 12'000'000; t += 150'000) {
        Actions o = b.Tick(Waiting(stand), answer, t);
        answer.clear();
        if (o.door_ask) {
            ++asks;
            answer = {Request{kDoorEvent, false}};  // the manager does not take it
        }
        chats += static_cast<int>(o.chat.size());
        refused_line = refused_line || Has(o.door_log, "-> refused");
        CHECK_FALSE(o.move_to);
    }
    CHECK(asks == static_cast<int>(CoopBossDoor::kAsks));
    CHECK(refused_line);
    REQUIRE(chats == 1);
    // No new entry in this fight: the old rule's line once, never a move past the door.
    Actions later = b.Tick(Waiting(), {}, 20'000'000);
    CHECK_FALSE(later.move_to);
    CHECK_FALSE(later.door_ask);
    CHECK(Has(later.log, "not moving in"));
}

TEST_CASE("boss door: solo (no fight known) and far away: nothing, switched off: today's rule") {
    Director solo;
    for (std::uint64_t t = 1'000'000; t <= 6'000'000; t += 250'000) {
        Actions o = solo.Tick(Waiting(), {}, t);
        CHECK_FALSE(o.move_to);
        CHECK_FALSE(o.door_ask);
        CHECK(o.door_log.empty());
    }
    Director far;
    FightOn(far);
    Local away = Waiting(kFar);
    for (std::uint64_t t = 3'000'000; t <= 6'000'000; t += 250'000) {
        CHECK_FALSE(far.Tick(away, {}, t).door_ask);
    }
    Director off;
    off.SetDoorEntry(false);
    FightOn(off);
    Actions o = off.Tick(Waiting(), {}, 3'000'000);
    CHECK_FALSE(o.move_to);
    CHECK_FALSE(o.door_ask);
    CHECK(Has(o.log, "not moving in"));
}

TEST_CASE("boss door: the requester's own ask is never dropped as played (the flag may be another game's)") {
    CoopLiveEvents::Requester own;
    own.WantOwn(kDoorEvent, kJabu, 0, CoopBossDoor::kAnswerUs, 0x1234);
    own.Expire(kJabu, 1'000'000, [](const std::string&) { return true; });
    CHECK(own.Waiting() == 1);
    // Bound to its scene and age: a given-up ask is never asked later elsewhere.
    own.Expire(kJabu, CoopBossDoor::kAnswerUs, [](const std::string&) { return false; });
    CHECK(own.Waiting() == 0);
    CoopLiveEvents::Requester moved;
    moved.WantOwn(kDoorEvent, kJabu, 0, CoopBossDoor::kAnswerUs, 0x1234);
    moved.Expire("Field", 1'000'000, [](const std::string&) { return false; });
    CHECK(moved.Waiting() == 0);
    CoopLiveEvents::Requester shared;
    shared.WantWith(kDoorEvent, {}, 0x1234);
    shared.Expire(kJabu, 1'000'000, [](const std::string&) { return true; });
    CHECK(shared.Waiting() == 0);
}


TEST_CASE("boss door phase 2: every door's stand is outside its room, King Dodongo's forward turned round (N3)") {
    for (std::uint8_t r = 0; r < 8; ++r) {
        const CoopLiveEvents::BossDoor* row = CoopLiveEvents::BossDoorOf(r);
        REQUIRE(row != nullptr);
        const CoopBoss::Room& room = *CoopBoss::RoomByIndex(r);
        const Vec s = CoopBossDoor::StandFor(*row, 1);
        const auto dist = [&](float x, float z) { return std::hypot(x - room.centre_x, z - room.centre_z); };
        CHECK(dist(s.x, s.z) > dist(row->x, row->z));  // farther from the room than the door: outside
    }
    const CoopLiveEvents::BossDoor* dodongo = CoopLiveEvents::BossDoorOf(1);
    CHECK(CoopBossDoor::StandFor(*dodongo, 1).x == doctest::Approx(dodongo->x - CoopBossDoor::kStandM));
}

TEST_CASE("boss door phase 2: the area reaches each boss door's height (Forest below its room, Shadow above)") {
    for (std::uint8_t r = 1; r < 8; ++r) {
        const CoopLiveEvents::BossDoor* row = CoopLiveEvents::BossDoorOf(r);
        const CoopBossScenes::Boss& boss = CoopBossScenes::Bosses()[r];
        const std::string scene(row->scene);
        const Vec stand = CoopBossDoor::StandFor(*row, 1);
        CHECK(CoopBossScenes::InArea(boss, scene, std::nullopt, scene, stand));
    }
    // Shadow's pit and Forest's room are still in it as before.
    const CoopBoss::Room& shadow = *CoopBoss::RoomByIndex(6);
    CHECK(CoopBossScenes::InArea(CoopBossScenes::Bosses()[6], "ShadowTemple", std::nullopt, "ShadowTemple",
                                 Vec{shadow.centre_x, shadow.y_low + 1.0f, shadow.centre_z}));
}

TEST_CASE("boss door phase 2: a boss lock still on in our game: never asked, today's line after kFindUs (N4)") {
    const CoopLiveEvents::BossDoor& row = *CoopLiveEvents::BossDoorOf(kBarinade);
    Entry e;
    e.Start(row, 2, 0);
    Entry::In in;
    in.free = true;
    in.here = true;
    in.made = false;
    in.door_found = true;
    in.unlocked = false;
    in.now_us = 1'000'000;
    CHECK_FALSE(e.Step(in).ask);
    in.unlocked = true;  // the group's open flag came: asked
    in.now_us = 1'100'000;
    CHECK(e.Step(in).ask);
    Entry f;
    f.Start(row, 2, 0);
    in.unlocked = false;
    in.now_us = CoopBossDoor::kFindUs;
    const Entry::Out out = f.Step(in);
    REQUIRE(out.outcome);
    CHECK(*out.outcome == Outcome::locked);
    CHECK(out.fallback);
    CHECK(std::string(CoopBossDoor::OutcomeName(Outcome::locked)) == "door locked here");
}

TEST_CASE("boss door phase 2: a room switched off keeps the walk-in rule, each guessed room names its line") {
    CHECK(CoopBossDoor::RoomsOffOf("ForestTemple, InsideJabuJabuBelly,Nowhere") == ((1u << 3) | (1u << 2)));
    CHECK(CoopBossDoor::RoomsOffOf("") == 0);
    CoopBossDoor::SetRoomsOff(1u << kBarinade);
    CHECK(CoopBossDoor::RowFor(kBarinade) == nullptr);
    CoopBossDoor::SetRoomsOff(0);
    CHECK(CoopBossDoor::RowFor(kBarinade) != nullptr);
    for (std::uint8_t r : {1, 3, 4, 5, 6, 7}) {
        CHECK(CoopBossDoor::GuessOf(r).find("confirmed by") != std::string_view::npos);
        CHECK(CoopBossDoor::GuessOf(r).find("overturned by") != std::string_view::npos);
    }
    CHECK(CoopBossDoor::GuessOf(0).empty());
    CHECK(CoopBossDoor::GuessOf(kBarinade).empty());
}
