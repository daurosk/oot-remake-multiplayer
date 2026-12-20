// Tests for another player's horse (lichii/hook/coop_ride.cpp, issue 199):
// what the rider sends and the copy the others draw under its puppet.
#include <doctest/doctest.h>

#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_objects_sync.h"
#include "coop_horse_guard.h"
#include "coop_lift_player.h"
#include "coop_ride.h"
#include "coop_ride_probe.h"
#include "coop_boss_native.h"
#include "coop_dbno_body.h"
#include "coop_test_paths.hpp"
#include <cstdio>
#include <cstring>

namespace proto = coop::protocol;
using CoopRide::HorseSeen;
using CoopRide::Mat3;
using CoopRide::Quat;
using CoopRide::Vec3;

namespace {

Quat Yaw(float degrees) {
    const float h = degrees * 3.14159265f / 360.0f;
    return {0.0f, std::sin(h), 0.0f, std::cos(h)};
}

bool Near(const Vec3& a, const Vec3& b, float eps = 1e-3f) {
    return std::fabs(a[0] - b[0]) < eps && std::fabs(a[1] - b[1]) < eps && std::fabs(a[2] - b[2]) < eps;
}

bool Near(const Mat3& a, const Mat3& b, float eps = 1e-3f) {
    for (int i = 0; i < 9; ++i) {
        if (std::fabs(a[i] - b[i]) >= eps) {
            return false;
        }
    }
    return true;
}

Vec3 Add(const Vec3& a, const Vec3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

// Through the codec, as the server relays it: player 2's.
proto::PlayerRide Relayed(proto::PlayerRide m) {
    m.player_number = 2;
    std::vector<std::uint8_t> bytes;
    REQUIRE(proto::encode(proto::Message{m}, bytes) == proto::Error::none);
    proto::Message back;
    REQUIRE(proto::decode(bytes, back) == proto::Error::none);
    return std::get<proto::PlayerRide>(back);
}

CoopPuppet::Remote Rider(const Vec3& at, const Quat& turn, const char* anim = "HorseMove") {
    CoopPuppet::Remote r;
    r.number = 2;
    r.scene = "HyruleField";
    r.position = at;
    r.rotation = turn;
    r.adult = true;
    r.anim = CoopPuppet::Anim{anim, 0.0f, 1.0f};
    return r;
}

constexpr std::uint32_t kP2Live = 1u << 2;

} // namespace

TEST_CASE("ride: a turn and a place in the rider's frame come back exactly") {
    const Mat3 frame = CoopPuppet::QuatToMatrix(Yaw(70.0f));
    const Mat3 horse = CoopPuppet::QuatToMatrix(Yaw(95.0f));
    CHECK(Near(CoopRide::Absolute(frame, CoopRide::Relative(frame, horse)), horse));
    const Vec3 d{0.3f, -1.2f, 0.8f};
    CHECK(Near(CoopRide::FromFrame(frame, CoopRide::ToFrame(frame, d)), d));
    // Turned with the rider, the offset turns too.
    const Mat3 other = CoopPuppet::QuatToMatrix(Yaw(160.0f));
    const Vec3 local = CoopRide::ToFrame(frame, d);
    const Vec3 turned = CoopRide::FromFrame(other, local);
    CHECK(std::fabs(std::hypot(turned[0], turned[2]) - std::hypot(d[0], d[2])) < 1e-3f);
    CHECK(std::fabs(turned[1] - d[1]) < 1e-3f);
}

TEST_CASE("ride: the rider sends its horse 30 times a second, and riding off when it gets down") {
    CoopRide::Rider rider;
    const Vec3 me{100.0f, 5.0f, -40.0f};
    const Quat turn = Yaw(30.0f);
    HorseSeen horse;
    horse.address = 0x1234;
    horse.position = Add(me, {0.0f, -1.1f, 0.2f});
    horse.rotation = CoopPuppet::QuatToMatrix(Yaw(35.0f));
    horse.animation = proto::Animation{"Gallop", 7.0f, 1.25f};
    HorseSeen far = horse;
    far.address = 0x9999;
    far.position = Add(me, {30.0f, 0.0f, 0.0f});

    // On foot: nothing, and no walk.
    CHECK_FALSE(rider.Wants(false, 1'000'000));
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 1'000'000));

    // Riding, the horse not seen (getting on): nothing yet.
    CHECK(rider.Wants(true, 1'000'000));
    CHECK_FALSE(rider.Tick(true, me, turn, {far}, 1'000'000));
    CHECK_FALSE(rider.Riding());
    CHECK_FALSE(rider.Wants(true, 1'010'000));  // a walk at most every 33 ms

    auto m = rider.Tick(true, me, turn, {far, horse}, 1'040'000);
    REQUIRE(m);
    CHECK(rider.Riding());
    CHECK(rider.Horse() == 0x1234);
    CHECK(m->flags == proto::kRideRiding);
    CHECK(m->horse == "Animal_Epona_Adult");
    REQUIRE(m->animation);
    CHECK(m->animation->name == "Gallop");
    // The offset is in the rider's frame: back in the world it is the horse's.
    const Mat3 frame = CoopPuppet::QuatToMatrix(turn);
    CHECK(Near(Add(me, CoopRide::FromFrame(frame, m->offset)), horse.position));
    CHECK(Near(CoopRide::Absolute(frame, CoopPuppet::QuatToMatrix(m->rotation)), horse.rotation));

    CHECK_FALSE(rider.Tick(true, me, turn, {horse}, 1'050'000));  // too soon
    CHECK(rider.Tick(true, me, turn, {horse}, 1'080'000));
    // Our place unread for a frame: no message and still riding (not a dismount,
    // which would make the others delete the horse and make it again).
    CHECK_FALSE(rider.Tick(true, std::nullopt, turn, {horse}, 1'080'500));
    CHECK(rider.Riding());

    // Off: at once, then twice more, then nothing.
    CHECK(rider.Wants(false, 1'081'000));
    auto off = rider.Tick(false, me, turn, {}, 1'081'000);
    REQUIRE(off);
    CHECK(off->flags == 0);
    CHECK(off->horse.empty());
    CHECK_FALSE(rider.Riding());
    CHECK_FALSE(rider.Tick(false, me, turn, {}, 1'090'000));
    CHECK(rider.Tick(false, me, turn, {}, 1'120'000));
    CHECK(rider.Tick(false, me, turn, {}, 1'160'000));
    CHECK_FALSE(rider.Tick(false, me, turn, {}, 1'200'000));
    CHECK_FALSE(rider.Wants(false, 1'300'000));
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{*off}, bytes) == proto::Error::none);
}

TEST_CASE("ride: the others draw the horse under the riding puppet, turned with it") {
    // The rider's game: its Link at `there`, its horse under it.
    CoopRide::Rider rider;
    const Vec3 there{10.0f, 0.0f, 10.0f};
    const Quat turn = Yaw(120.0f);
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = Add(there, CoopRide::FromFrame(CoopPuppet::QuatToMatrix(turn), {0.0f, -1.0f, 0.3f}));
    horse.rotation = CoopPuppet::QuatToMatrix(Yaw(125.0f));
    horse.animation = proto::Animation{"Run", 10.0f, 1.0f};
    auto sent = rider.Tick(true, there, turn, {horse}, 5'000'000);
    REQUIRE(sent);

    CoopRide::Rides rides;
    rides.Receive(Relayed(*sent), 5'000'000);
    const std::optional<std::string> scene = std::string("HyruleField");

    // The puppet shows a little behind (interpolation): the horse goes where
    // the puppet is, not where the rider is now.
    const Vec3 puppet{9.5f, 0.0f, 9.8f};
    auto copies = rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 5'100'000);
    REQUIRE(copies.size() == 1);
    const auto& c = copies[0];
    CHECK(c.actor == "Animal_Epona_Adult");
    CHECK((c.key >> 61) == 1);
    CHECK(c.place);
    CHECK(Near(c.position, Add(puppet, CoopRide::FromFrame(CoopPuppet::QuatToMatrix(turn), {0.0f, -1.0f, 0.3f}))));
    REQUIRE(c.rotation);
    CHECK(Near(*c.rotation, horse.rotation));
    REQUIRE(c.animation);
    CHECK(c.animation->name == "Run");
    CHECK(c.animation->frame > 10.0f);  // moved on by the 100 ms since it was sent
    const auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona)");
    CHECK(rides.Changes().empty());

    // Same key while the ride goes on.
    rides.Receive(Relayed(*rider.Tick(true, there, turn, {horse}, 5'040'000)), 5'140'000);
    auto again = rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 5'150'000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].key == c.key);

    // No horse while: their puppet is not live, they are elsewhere, our cutscene runs.
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn)}, 0, 5'160'000).empty());
    CHECK(rides.Plan(std::string("LonLonRanch"), false, {Rider(puppet, turn)}, kP2Live, 5'170'000).empty());
    CHECK(rides.Plan(scene, true, {Rider(puppet, turn)}, kP2Live, 5'180'000).empty());
    // The rider's game says when the ride ends, not the puppet's sampled
    // command (it can trail or miss a frame): the horse stays under it.
    (void)rides.Changes();
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn, "Wait")}, kP2Live, 5'190'000).size() == 1);
    CHECK(rides.Changes().size() == 1);  // "P2 rides" again after our cutscene
    // A child never gets a horse (only an adult rides Epona).
    CoopPuppet::Remote child = Rider(puppet, turn);
    child.adult = false;
    CHECK(rides.Plan(scene, false, {child}, kP2Live, 5'192'000).empty());
    CHECK(rides.Plan(scene, false, {child}, kP2Live, 5'194'000).empty());
    CHECK(rides.Changes().size() == 1);  // "P2 off the horse" once, not per frame
    // Stale (riding off lost): gone after kStaleUs once their command no longer names a horse.
    auto back_on = rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 5'200'000);
    CHECK(back_on.size() == 1);
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn, "Wait")}, kP2Live,
                     5'140'000 + CoopRide::Rides::kStaleUs + 1)
              .empty());
    // fix-epona-ride-sync-0144: still riding on their screen with their rides lost: a horse at the seat under them.
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 5'140'000 + CoopRide::Rides::kStaleUs + 2)
              .size() == 1);

    // Riding off, then on again: a new key, so a new copy is made.
    proto::PlayerRide off;
    rides.Receive(Relayed(off), 6'000'000);
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 6'010'000).empty());
    rides.Receive(Relayed(*sent), 6'100'000);
    auto remount = rides.Plan(scene, false, {Rider(puppet, turn)}, kP2Live, 6'110'000);
    REQUIRE(remount.size() == 1);
    CHECK(remount[0].key != c.key);

    // The player left: nothing kept.
    rides.Forget(2);
    CHECK(rides.Plan(scene, false, {Rider(puppet, turn, "Wait")}, kP2Live, 6'120'000).empty());
}

TEST_CASE("ride: a player who never sent a ride is still seated on a horse (fix-epona-ride-sync-0144)") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    // Owner 12-14: P1's puppet rode (HorseWait ... DismountHorse) and no PLAYER_RIDE of theirs was heard: they
    // floated. Their command names a horse: one copy under them at the seat, turned with them, no animation of its own.
    const Vec3 at{10.0f, 151.8f, 20.0f};
    const Quat turn = Yaw(30.0f);
    auto copies = rides.Plan(scene, false, {Rider(at, turn, "HorseWait")}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].actor == "Animal_Epona_Adult");
    CHECK((copies[0].key >> 61) == 1);
    CHECK(Near(copies[0].position,
               Add(at, CoopRide::FromFrame(CoopPuppet::QuatToMatrix(turn), CoopRide::Rides::kSeat))));
    REQUIRE(copies[0].rotation);
    CHECK(Near(*copies[0].rotation, CoopPuppet::QuatToMatrix(turn)));
    CHECK_FALSE(copies[0].animation);
    const std::uint64_t key = copies[0].key;
    auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2 rides on their screen with no PLAYER_RIDE from their game: Animal_Epona_Adult under them "
                        "at the seat (horse copy CoopRide_Epona)");
    // On foot on their screen: no horse (nothing tells where she is).
    CHECK(rides.Plan(scene, false, {Rider(at, turn, "Wait")}, kP2Live, 1'010'000).empty());
    changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2 off the horse (copy deleted)");
    // Not while their puppet is not live, elsewhere, in our cutscene, or for a child.
    CHECK(rides.Plan(scene, false, {Rider(at, turn)}, 0, 1'020'000).empty());
    CHECK(rides.Plan(std::string("LonLonRanch"), false, {Rider(at, turn)}, kP2Live, 1'030'000).empty());
    CHECK(rides.Plan(scene, true, {Rider(at, turn)}, kP2Live, 1'040'000).empty());
    CoopPuppet::Remote child = Rider(at, turn);
    child.adult = false;
    CHECK(rides.Plan(scene, false, {child}, kP2Live, 1'050'000).empty());

    // Shown again after those frames without her: a new copy (design-epona-p4-fail-0144 P1: the Director never makes a
    // key twice, and the old copy was deleted).
    const std::uint64_t seat_key = rides.Plan(scene, false, {Rider(at, turn)}, kP2Live, 1'060'000).front().key;
    CHECK(seat_key != key);
    (void)rides.Changes();
    // Their game's ride comes after all: the same copy (the seat copy's key), now at their offset.
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.2f, 0.2f};
    rides.Receive(Relayed(on), 1'070'000);
    copies = rides.Plan(scene, false, {Rider(at, turn)}, kP2Live, 1'080'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == seat_key);
    CHECK(Near(copies[0].position, Add(at, CoopRide::FromFrame(CoopPuppet::QuatToMatrix(turn), on.offset))));
    changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona, the same copy)");
    // Heard: their first ride; the seat is now theirs for any rider whose game sends none.
    const auto heard = rides.Heard();
    REQUIRE(heard.size() == 1);
    CHECK(heard[0] == "heard P2: riding Animal_Epona_Adult");
    CHECK(rides.Heard().empty());
    CHECK(Near(rides.Seat(), on.offset));

    // Their game says off (a fresh ride with no flags): believed, though the sampled command still names a horse.
    rides.Receive(Relayed(proto::PlayerRide{}), 1'100'000);
    CHECK(rides.Plan(scene, false, {Rider(at, turn)}, kP2Live, 1'110'000).empty());
    REQUIRE(rides.Heard().size() == 1);
    // Riding off sent three times: heard once.
    rides.Receive(Relayed(proto::PlayerRide{}), 1'130'000);
    CHECK(rides.Heard().empty());
}

TEST_CASE("ride: the seat is our own when we ride, and a bad one is not taken (fix-epona-ride-sync-0144)") {
    CoopRide::Rides rides;
    CHECK(Near(rides.Seat(), CoopRide::Rides::kSeat));
    rides.SetSeat({0.0f, -1.5f, 0.1f});
    CHECK(Near(rides.Seat(), Vec3{0.0f, -1.5f, 0.1f}));
    rides.SetSeat({0.0f, std::nanf(""), 0.0f});
    CHECK(Near(rides.Seat(), Vec3{0.0f, -1.5f, 0.1f}));
    auto copies = rides.Plan(std::string("HyruleField"), false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, Vec3{0.0f, -1.5f, 0.1f}));
}

TEST_CASE("ride: a rider's puppet shows in its riding command, never parked or hidden") {
    CoopPuppet::Planner planner;
    auto in = planner.Plan(0x1000, std::string("HyruleField"), std::nullopt, false,
                           {Rider({0, 0, 0}, Yaw(0))}, 0);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].show == CoopPuppet::Show::show);
    CHECK(std::string(in.targets[0].why) == "riding");
}

TEST_CASE("ride: the ridable horse is never a shared object (one horse per game)") {
    CHECK(CoopRide::IsHorse(CoopRide::kHorse));
    CHECK_FALSE(CoopObjects::IsShared(CoopRide::kHorse));
}

TEST_CASE("ride: the highest player number rides too (16 players), one past it is ignored") {
    CoopRide::Rider rider;
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = {0.0f, -1.0f, 0.0f};
    horse.rotation = CoopPuppet::QuatToMatrix(Yaw(0.0f));
    auto sent = rider.Tick(true, CoopRide::Vec3{0.0f, 0.0f, 0.0f}, Yaw(0.0f), {horse}, 5'000'000);
    REQUIRE(sent);
    const std::uint8_t top = proto::kMaxPlayers;
    for (const std::uint8_t n : {top, static_cast<std::uint8_t>(top + 1)}) {
        CoopRide::Rides rides;
        proto::PlayerRide m = Relayed(*sent);
        m.player_number = n;
        rides.Receive(m, 5'000'000);
        CoopPuppet::Remote r = Rider({0.0f, 0.0f, 0.0f}, Yaw(0.0f));
        r.number = n;
        const auto copies = rides.Plan(std::string("HyruleField"), false, {r}, 1u << n, 5'010'000);
        CHECK(copies.size() == (n == top ? 1u : 0u));
    }
}

// epona-sync (protocol 17): every player has their own Epona, seen by the others while nobody rides her too.

TEST_CASE("epona-sync: a game that has won Epona sends her while nobody rides her, and one horse on and off") {
    CoopRide::Rider rider;
    const Vec3 me{0.0f, 0.0f, 0.0f};
    const Quat turn = Yaw(0.0f);
    HorseSeen horse;
    horse.address = 0x77;
    horse.position = {40.0f, 2.0f, -15.0f};
    horse.rotation = CoopPuppet::QuatToMatrix(Yaw(200.0f));
    horse.animation = proto::Animation{"Wait", 3.0f, 1.0f};

    // Epona not won here (the ranch's Epona is every game's own): on foot nothing is sent, no walk.
    CHECK_FALSE(rider.Wants(false, 1'000'000));
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 1'000'000));
    CHECK_FALSE(rider.Free());

    // Won: she is looked for, and sent where she is in the world.
    CHECK(rider.Wants(false, 1'000'000, true));
    auto m = rider.Tick(false, me, turn, {horse}, 1'000'000, true);
    REQUIRE(m);
    CHECK(m->flags == proto::kRideFree);
    CHECK(m->horse == "Animal_Epona_Adult");
    CHECK(Near(m->place, horse.position));
    CHECK(Near(m->offset, Vec3{0.0f, 0.0f, 0.0f}));
    CHECK(Near(CoopPuppet::QuatToMatrix(m->rotation), horse.rotation));
    REQUIRE(m->animation);
    CHECK(m->animation->name == "Wait");
    CHECK(rider.Free());
    CHECK_FALSE(rider.Riding());
    CHECK(rider.Horse() == 0x77);
    CHECK(Relayed(*m).flags == proto::kRideFree);  // the codec takes it

    // Standing still: about 7 a second. Moving: 30 a second.
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 1'040'000, true));
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 1'140'000, true));
    CHECK(rider.Tick(false, me, turn, {horse}, 1'150'000, true));
    horse.position[0] += 0.5f;
    CHECK(rider.Tick(false, me, turn, {horse}, 1'183'000, true));
    horse.position[0] += 0.5f;
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 1'190'000, true));

    // Getting on: riding at once, the same horse.
    const Vec3 saddle = Add(horse.position, {0.0f, 1.1f, 0.0f});
    CHECK(rider.Wants(true, 1'200'000, true));
    auto on = rider.Tick(true, saddle, turn, {horse}, 1'200'000, true);
    REQUIRE(on);
    CHECK(on->flags == proto::kRideRiding);
    CHECK(rider.Riding());
    CHECK_FALSE(rider.Free());
    CHECK(rider.Horse() == 0x77);

    // Getting off: free at once, never "off" in between (the others keep the copy).
    CHECK(rider.Wants(false, 1'201'000, true));
    auto down = rider.Tick(false, saddle, turn, {horse}, 1'201'000, true);
    REQUIRE(down);
    CHECK(down->flags == proto::kRideFree);
    CHECK(rider.Free());
    CHECK_FALSE(rider.Riding());

    // Another horse nearer to us does not take her place: the one we sent stays ours.
    HorseSeen other = horse;
    other.address = 0x88;
    other.position = saddle;
    auto same = rider.Tick(false, saddle, turn, {other, horse}, 1'360'000, true);
    REQUIRE(same);
    CHECK(Near(same->place, horse.position));

    // Not seen on one walk: not gone. Not seen for 0.4 s: off, three times, then she is looked for again.
    CHECK_FALSE(rider.Tick(false, saddle, turn, {}, 1'400'000, true));
    CHECK(rider.Free());
    auto off = rider.Tick(false, saddle, turn, {}, 1'761'000, true);
    REQUIRE(off);
    CHECK(off->flags == 0);
    CHECK(off->horse.empty());
    CHECK_FALSE(rider.Free());
    CHECK(rider.Wants(false, 1'800'000, true));
    CHECK(rider.Tick(false, saddle, turn, {}, 1'800'000, true));
    CHECK(rider.Tick(false, saddle, turn, {}, 1'840'000, true));
    CHECK_FALSE(rider.Tick(false, saddle, turn, {}, 1'880'000, true));
    CHECK_FALSE(rider.Wants(false, 1'920'000, true));  // twice a second while she is not out
    CHECK(rider.Wants(false, 2'400'000, true));

    // A place no world has is never sent.
    rider.Reset();
    horse.position[2] = 2.0f * proto::kMaxRidePlace;
    CHECK_FALSE(rider.Tick(false, me, turn, {horse}, 3'000'000, true));
}

TEST_CASE("epona-sync: the others draw a free Epona where her owner's game has her, one copy on and off") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide loose;
    loose.flags = proto::kRideFree;
    loose.horse = "Animal_Epona_Adult";
    loose.place = {50.0f, 1.0f, 60.0f};
    loose.rotation = Yaw(90.0f);
    loose.animation = proto::Animation{"Wait", 2.0f, 1.0f};
    rides.Receive(Relayed(loose), 1'000'000);

    // Her owner stands 30 m away on foot: the horse is at her own place, not by the puppet.
    auto copies = rides.Plan(scene, false, {Rider({20.0f, 1.0f, 60.0f}, Yaw(10.0f), "Wait")}, kP2Live, 1'050'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].actor == "Animal_Epona_Adult");
    CHECK((copies[0].key >> 61) == 1);
    CHECK(Near(copies[0].position, Vec3{50.0f, 1.0f, 60.0f}));
    REQUIRE(copies[0].rotation);
    CHECK(Near(*copies[0].rotation, CoopPuppet::QuatToMatrix(Yaw(90.0f))));
    REQUIRE(copies[0].animation);
    CHECK(copies[0].animation->frame > 2.0f);
    const std::uint64_t key = copies[0].key;
    auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2's Animal_Epona_Adult is here, nobody on her (horse copy CoopRide_Epona)");

    // The owner gets on: the same copy (one key), now under the puppet.
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.1f, 0.0f};
    rides.Receive(Relayed(on), 1'100'000);
    copies = rides.Plan(scene, false, {Rider({50.0f, 2.1f, 60.0f}, Yaw(90.0f))}, kP2Live, 1'120'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == key);
    CHECK(Near(copies[0].position, Vec3{50.0f, 1.0f, 60.0f}));
    changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona, the same copy)");

    // And off again: still the same copy, waiting where it was left.
    rides.Receive(Relayed(loose), 1'200'000);
    copies = rides.Plan(scene, false, {Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait")}, kP2Live, 1'220'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == key);
    changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2's Animal_Epona_Adult waits, nobody on her (the same copy)");

    // fix-epona-ride-sync-0144: the owner's puppet is not live here (still being made, or its pack is missing): their
    // free Epona still stands where their game has her (she is not under that puppet), the same copy.
    copies = rides.Plan(scene, false, {Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait")}, 0, 1'230'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == key);
    CHECK(rides.Changes().empty());
    // In another place (or our cutscene): gone.
    CHECK(rides.Plan(std::string("LonLonRanch"), false, {Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait")}, 0,
                     1'240'000)
              .empty());
    changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == "P2's horse gone (copy deleted)");

    // Not heard of for 0.6 s: gone.
    CHECK(rides.Plan(scene, false, {Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait")}, kP2Live, 1'900'000).empty());

    // Gone (off) and called again: a new copy.
    rides.Receive(Relayed(proto::PlayerRide{}), 2'000'000);
    rides.Receive(Relayed(loose), 2'100'000);
    copies = rides.Plan(scene, false, {Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait")}, kP2Live, 2'110'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key != key);

    // A child owner (their game is in the past): no adult Epona drawn for them.
    CoopPuppet::Remote child = Rider({48.0f, 1.0f, 60.0f}, Yaw(90.0f), "Wait");
    child.adult = false;
    CHECK(rides.Plan(scene, false, {child}, kP2Live, 2'120'000).empty());
}

// design-epona-p4-fail-0144 P1 (fault 2): the Director makes one actor per key, never twice. The rider's PLAYER_RIDE
// never stops while the WATCHER leaves and comes back (or has a cutscene), so the mount stays the same: the key must
// still be new each time she is shown again, or the watcher sees no horse.
TEST_CASE("epona-p4-fail P1: a horse shown again after the watcher's scene change, cutscene or a free horse: a new key") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.1f, 0.0f};
    std::uint64_t now = 1'000'000;
    rides.Receive(Relayed(on), now);
    auto copies = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000);
    REQUIRE(copies.size() == 1);
    const std::uint64_t first = copies[0].key;
    // The watcher (us) goes to Kakariko and back; their rides keep coming all the while.
    for (int i = 0; i < 10; ++i) {
        now += 100'000;
        rides.Receive(Relayed(on), now);
        CHECK(rides.Plan(std::string("KakarikoVillage"), false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000)
                  .empty());
    }
    now += 100'000;
    rides.Receive(Relayed(on), now);
    copies = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000);
    REQUIRE(copies.size() == 1);
    const std::uint64_t second = copies[0].key;
    CHECK(second != first);
    CHECK((second >> 61) == 1);
    CHECK(((second >> 32) & 0xff) == 2);
    CHECK((second & 0xffffffffull) > (first & 0xffffffffull));  // PoseTargets: the newest is the highest
    // Shown on: the same key.
    now += 33'000;
    rides.Receive(Relayed(on), now);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).front().key == second);
    // Our cutscene, the ride never stopping: a new key after it.
    now += 33'000;
    rides.Receive(Relayed(on), now);
    CHECK(rides.Plan(scene, true, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).empty());
    now += 33'000;
    rides.Receive(Relayed(on), now);
    copies = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000);
    REQUIRE(copies.size() == 1);
    const std::uint64_t third = copies[0].key;
    CHECK(third != second);
    CHECK(third != first);
    // Their puppet re-made (not live for a frame): a new key too.
    now += 33'000;
    rides.Receive(Relayed(on), now);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, 0, now + 10'000).empty());
    now += 33'000;
    rides.Receive(Relayed(on), now);
    const std::uint64_t fourth = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).front().key;
    CHECK(fourth != third);

    // A free horse: we leave and come back while their game sends her all the while: a new key.
    proto::PlayerRide loose;
    loose.flags = proto::kRideFree;
    loose.horse = "Animal_Epona_Adult";
    loose.place = {5.0f, 0.0f, 5.0f};
    now += 33'000;
    rides.Receive(Relayed(loose), now);
    const std::uint64_t free_key =
        rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0), "Wait")}, kP2Live, now + 10'000).front().key;
    CHECK(free_key == fourth);  // getting off in view: the same copy
    now += 33'000;
    rides.Receive(Relayed(loose), now);
    CHECK(rides.Plan(std::string("LonLonRanch"), false, {Rider({0, 0, 0}, Yaw(0), "Wait")}, kP2Live, now + 10'000)
              .empty());
    now += 33'000;
    rides.Receive(Relayed(loose), now);
    copies = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0), "Wait")}, kP2Live, now + 10'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key != free_key);
    const std::uint64_t back = copies[0].key;
    // Riding -> free -> riding in view: one key throughout.
    now += 33'000;
    rides.Receive(Relayed(on), now);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).front().key == back);
    now += 33'000;
    rides.Receive(Relayed(loose), now);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0), "Wait")}, kP2Live, now + 10'000).front().key == back);
    now += 33'000;
    rides.Receive(Relayed(on), now);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).front().key == back);
    // They leave the game and join again: never a key given before.
    rides.Forget(2);
    now += 33'000;
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0), "Wait")}, kP2Live, now + 10'000).empty());
    now += 33'000;
    rides.Receive(Relayed(on), now);
    const std::uint64_t rejoined = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, now + 10'000).front().key;
    for (const std::uint64_t old : {first, second, third, fourth, back}) {
        CHECK(rejoined != old);
    }
}

TEST_CASE("epona-p4-fail P1: a seat-only copy keeps its key when their game's first ride comes") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    auto copies = rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0), "HorseWait")}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    const std::uint64_t key = copies[0].key;
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.1f, 0.0f};
    rides.Receive(Relayed(on), 1'010'000);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, 1'020'000).front().key == key);
    // Off and on again in view (their new ride): a new copy, as before.
    rides.Receive(Relayed(proto::PlayerRide{}), 1'030'000);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, 1'040'000).empty());
    rides.Receive(Relayed(on), 1'050'000);
    CHECK(rides.Plan(scene, false, {Rider({0, 0, 0}, Yaw(0))}, kP2Live, 1'060'000).front().key != key);
}

// design-epona-p4-fail-0144 P2 (fault 3): a real-horse copy is never a ride target: her sender gets our reason bit.
TEST_CASE("epona-p4-fail P2: each horse copy's ride prompt is switched off once, a set one is left, a stuck one given up") {
    using N = CoopRide::NoRidePrompt;
    N prompt;
    // No copies (the switch off, or none live): nothing to call or say.
    auto step = prompt.Frame({});
    CHECK_FALSE(step.call);
    CHECK(step.lines.empty());
    // A copy with no reason set: one call, for her sender.
    N::Copy a{2, 0x1000, 0x2000, 0};
    step = prompt.Frame({a});
    REQUIRE(step.call);
    CHECK(step.call->sender == 0x2000);
    CHECK(step.call->actor == 0x1000);
    prompt.Called(*step.call);
    // The read shows our bit: no call, said once.
    a.reasons = 1u << N::kReason;
    step = prompt.Frame({a});
    CHECK_FALSE(step.call);
    REQUIRE(step.lines.size() == 1);
    CHECK(step.lines[0] == "P2's horse copy 0x1000: no ride prompt (the game's attention switch)");
    CHECK(prompt.Frame({a}).lines.empty());
    // Another reason the game set (its own) does not count as ours.
    N::Copy b{3, 0x3000, 0x4000, 1u << 2};
    step = prompt.Frame({a, b});
    REQUIRE(step.call);
    CHECK(step.call->actor == 0x3000);
    // A sender whose bit never comes: three calls, then given up and refused (a copy we cannot lock is not kept).
    N::Copy c{4, 0x5000, 0x6000, 0};
    N stuck;
    for (unsigned i = 0; i < N::kTries; ++i) {
        step = stuck.Frame({c});
        REQUIRE(step.call);
        stuck.Called(*step.call);
    }
    step = stuck.Frame({c});
    CHECK_FALSE(step.call);
    REQUIRE(step.warnings.size() == 1);
    REQUIRE(step.refuse.size() == 1);
    CHECK(step.refuse[0] == 0x5000);
    step = stuck.Frame({c});
    CHECK_FALSE(step.call);
    CHECK(step.refuse.empty());
    // Gone and a new copy at the same place in memory: switched off afresh.
    CHECK_FALSE(stuck.Frame({}).call);
    CHECK(stuck.Frame({c}).call);
    // The reason is the one our lock-on switch uses (no game call passes it).
    CHECK(N::kReason == 31u);
}

TEST_CASE("anim-sync-all: each player's live horse copy is a pose target, the newest mount first, no other copy") {
    const std::uint64_t ride = CoopRide::Rides::kKeyBit;
    const std::map<std::uint64_t, std::uint64_t> live{
        {ride | (std::uint64_t{2} << 32) | 5, 0x1000},     // P2's horse, mount 5
        {ride | (std::uint64_t{16} << 32) | 1, 0x2000},    // P16's
        {ride | (std::uint64_t{0} << 32) | 1, 0x3000},     // no player 0
        {ride | (std::uint64_t{3} << 32) | 1, 0},          // not made yet
        {(1ull << 63) | (std::uint64_t{2} << 32), 0x4000},  // an enemy copy
        {(1ull << 62) | (std::uint64_t{2} << 32), 0x5000},  // a drop
        {(1ull << 59) | (std::uint64_t{2} << 32), 0x6000},  // a form
        {ride | (1ull << 58) | (std::uint64_t{2} << 32), 0x7000},  // not a ride key
        {std::uint64_t{7}, 0x8000},                          // a shared object
    };
    const auto targets = CoopRide::PoseTargets(live);
    REQUIRE(targets.size() == 2);
    CHECK(targets[0].number == 2);
    CHECK(targets[0].actor == 0x1000);
    CHECK(targets[0].order == 5);
    CHECK(targets[1].number == 16);
    CHECK(targets[1].actor == 0x2000);
}

// build-sync-epona-0144 P1: a free horse copy glides from where it was drawn, taken forward by her heard speed, and is
// put back on her owner's place when it drifted too far. Before: put at each heard place (30-a-second steps), and a
// rider getting off left her copy jumping to her owner's newer place away from where it stood under them.
TEST_CASE("sync-epona P1: a free horse copy glides, keeps her heard speed, and is put back past the drift") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide loose;
    loose.flags = proto::kRideFree;
    loose.horse = "Animal_Epona_Adult";
    loose.place = {50.0f, 1.0f, 60.0f};
    loose.rotation = Yaw(0.0f);
    rides.Receive(Relayed(loose), 1'000'000);
    auto copies = rides.Plan(scene, false, {Rider({20.0f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, Vec3{50.0f, 1.0f, 60.0f}));  // first drawn: put there at once
    // She trots on at 6 m/s (0.2 m in 33 ms): the copy is taken forward by that speed between the heard places.
    loose.place = {50.2f, 1.0f, 60.0f};
    rides.Receive(Relayed(loose), 1'033'000);
    copies = rides.Plan(scene, false, {Rider({20.0f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, 1'050'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].position[0] > 50.2f);  // past the last heard place, by her speed
    CHECK(copies[0].position[0] < 50.4f);  // never a step past what her speed gives
    // Her owner's place jumps 10 m (a warp, a lost run of sends): put back there at once, one log line.
    rides.Changes();
    loose.place = {60.2f, 1.0f, 60.0f};
    rides.Receive(Relayed(loose), 1'400'000);
    copies = rides.Plan(scene, false, {Rider({20.0f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, 1'400'000);
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, Vec3{60.2f, 1.0f, 60.0f}));
    const auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].find("P2's Animal_Epona_Adult copy put back on her owner's place") == 0);
}

TEST_CASE("sync-epona P1: getting off, the free copy starts where it stood under the rider, not at a jump") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.7f, 0.0f};
    rides.Receive(Relayed(on), 1'000'000);
    // Their puppet is drawn a little behind their game (its smoothing): the copy under it at x 40.
    auto copies = rides.Plan(scene, false, {Rider({40.0f, 2.7f, 60.0f}, Yaw(0.0f))}, kP2Live, 1'010'000);
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, Vec3{40.0f, 1.0f, 60.0f}));
    // Their game says she stands free at x 41.5 (1.5 m ahead of where we drew her): no jump, a glide.
    proto::PlayerRide loose;
    loose.flags = proto::kRideFree;
    loose.horse = "Animal_Epona_Adult";
    loose.place = {41.5f, 1.0f, 60.0f};
    loose.rotation = Yaw(0.0f);
    rides.Receive(Relayed(loose), 1'020'000);
    copies = rides.Plan(scene, false, {Rider({40.5f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, 1'026'000);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].position[0] > 40.0f);
    CHECK(copies[0].position[0] < 41.0f);
    // ...and there within half a second.
    for (std::uint64_t t = 1'043'000; t <= 1'500'000; t += 17'000) {
        if (t % 136'000 < 17'000) rides.Receive(Relayed(loose), t);
        copies = rides.Plan(scene, false, {Rider({40.5f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, t);
    }
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, Vec3{41.5f, 1.0f, 60.0f}, 0.01f));
}

// build-sync-epona-0144 P2: their game still says riding (its off late or lost) while their command has been on foot
// for a second: the copy gets off too and stays where it stood; it never walks along under a rider on foot.
TEST_CASE("sync-epona P2: a rider on foot for a second while their game says riding: the copy gets off and stays") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.7f, 0.0f};
    rides.Receive(Relayed(on), 1'000'000);
    auto copies = rides.Plan(scene, false, {Rider({40.0f, 2.7f, 60.0f}, Yaw(0.0f))}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    const auto key = copies[0].key;
    rides.Changes();
    // On foot (their command) but riding still heard: under 1 s the copy still follows them (a trailing command).
    std::uint64_t t = 1'000'000;
    for (; t < 1'900'000; t += 100'000) {
        rides.Receive(Relayed(on), t);
        copies = rides.Plan(scene, false, {Rider({40.0f + float(t - 1'000'000) / 1e5f, 1.0f, 60.0f}, Yaw(0.0f), "Run")},
                            kP2Live, t + 1);
    }
    REQUIRE(copies.size() == 1);
    CHECK(rides.Changes().empty());
    // Past 1 s: the copy stands where it was last drawn, the same key, one log line; it no longer follows them.
    rides.Receive(Relayed(on), 2'000'000);
    copies = rides.Plan(scene, false, {Rider({60.0f, 1.0f, 60.0f}, Yaw(0.0f), "Run")}, kP2Live, 2'000'001);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == key);
    const Vec3 stood = copies[0].position;
    CHECK(stood[0] < 50.0f);
    auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].find("P2 got off on their screen") == 0);
    rides.Receive(Relayed(on), 2'100'000);
    copies = rides.Plan(scene, false, {Rider({70.0f, 1.0f, 60.0f}, Yaw(0.0f), "Run")}, kP2Live, 2'100'001);
    REQUIRE(copies.size() == 1);
    CHECK(Near(copies[0].position, stood));
    // Their game's off comes: the copy goes, as any getting off.
    rides.Receive(Relayed(proto::PlayerRide{}), 2'200'000);
    copies = rides.Plan(scene, false, {Rider({70.0f, 1.0f, 60.0f}, Yaw(0.0f), "Run")}, kP2Live, 2'200'001);
    CHECK(copies.empty());
}

TEST_CASE("sync-epona P2: riding again within the second keeps the copy under them (no get-off)") {
    CoopRide::Rides rides;
    const std::optional<std::string> scene = std::string("HyruleField");
    proto::PlayerRide on;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.7f, 0.0f};
    for (std::uint64_t t = 1'000'000; t < 3'000'000; t += 100'000) {
        rides.Receive(Relayed(on), t);
        // A command that misses a riding frame now and then (every fifth sample on foot)
        const bool miss = (t / 100'000) % 5 == 0;
        const auto copies = rides.Plan(scene, false, {Rider({40.0f, 2.7f, 60.0f + float(t) / 1e6f}, Yaw(0.0f),
                                                          miss ? "Wait" : "HorseMove")},
                                       kP2Live, t + 1);
        REQUIRE(copies.size() == 1);
        CHECK(Near(copies[0].position, Vec3{40.0f, 1.0f, 60.0f + float(t) / 1e6f}));
    }
}

// build-sync-epona-0144 P1 guards: another player's horse here is never the game's own horse (it would run on its own
// AI, become our owned or last-ridden horse, answer our Epona's Song, or write the spur/carrot HUD): its copy is only
// ever the stand-in, and our own horse walk never takes a copy for ours.
TEST_CASE("sync-epona P1: a horse copy is only ever the stand-in, never ours to ride, call or send") {
    CHECK(CoopRide::IsHorse("Animal_Epona_Adult"));
    CHECK_FALSE(CoopRide::IsHorse(CoopRide::kHorseStandIn));
    CHECK(CoopSpawn::StandInOnly("Animal_Epona_Adult"));
    CHECK(std::string(CoopSpawn::StandIn("Animal_Epona_Adult")) == std::string(CoopRide::kHorseStandIn));
    CoopRide::Rides rides;
    proto::PlayerRide loose;
    loose.flags = proto::kRideFree;
    loose.horse = "Animal_Epona_Adult";
    loose.place = {50.0f, 1.0f, 60.0f};
    loose.rotation = Yaw(0.0f);
    rides.Receive(Relayed(loose), 1'000'000);
    const auto copies =
        rides.Plan(std::string("HyruleField"), false, {Rider({20.0f, 1.0f, 60.0f}, Yaw(0.0f), "Wait")}, kP2Live, 1'000'000);
    REQUIRE(copies.size() == 1);
    CHECK_FALSE(copies[0].real);  // never the game's own actor whatever the pack has
}

// design-epona-native-seat-0144 P1 (LICHII_COOP_HORSE_SEAT): the copy is the game's own Animal_Epona_Adult, its brain
// held, never ours. Before: always the stand-in (no Ridable), and nothing kept our scans off a copy.
TEST_CASE("native-seat P1: switch on, the copy is the game's own Animal_Epona_Adult (real, setter), off the stand-in") {
    CoopRide::Rider rider;
    const Vec3 there{10.0f, 0.0f, 10.0f};
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = {10.0f, -1.0f, 10.3f};
    auto sent = rider.Tick(true, there, Yaw(0.0f), {horse}, 5'000'000);
    REQUIRE(sent);
    const std::optional<std::string> scene = std::string("HyruleField");
    for (const bool native : {false, true}) {
        CoopRide::Rides rides;
        rides.SetNative(native);
        rides.Receive(Relayed(*sent), 5'000'000);
        const auto copies = rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 5'010'000);
        REQUIRE(copies.size() == 1);
        CHECK(copies[0].actor == "Animal_Epona_Adult");
        CHECK(copies[0].real == native);
        CHECK(copies[0].setter == native);
        const auto changes = rides.Changes();
        REQUIRE(changes.size() == 1);
        CHECK(changes[0] == (native ? "P2 rides Animal_Epona_Adult (horse copy the game's Animal_Epona_Adult, brain held)"
                                    : "P2 rides Animal_Epona_Adult (horse copy CoopRide_Epona)"));
    }
}

TEST_CASE("native-seat P1: the live horse copies are known to the hold and every scan, and no scan takes one for ours") {
    const std::uint64_t ride = CoopRide::Rides::kKeyBit;
    const std::map<std::uint64_t, std::uint64_t> live{
        {ride | (std::uint64_t{2} << 32) | 1, 0x1000},     // P2's horse copy
        {ride | (std::uint64_t{3} << 32) | 4, 0},          // not made yet
        {(1ull << 63) | (std::uint64_t{2} << 32), 0x4000},  // an enemy copy
    };
    const auto copies = CoopRide::CopyHorses(live);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0] == 0x1000);
    CoopRide::SetCopyHorseActors(copies);
    CHECK(CoopRide::IsCopyHorse(0x1000));
    CHECK_FALSE(CoopRide::IsCopyHorse(0x4000));
    CHECK_FALSE(CoopRide::IsCopyHorse(0));
    CHECK(CoopRide::CopyHorseActors() == copies);

    // Our game has won Epona and stands on foot 2 m from P2's copy (within Rider::kNear): the walk sees two
    // Animal_Epona_Adult; with the copy left out, only our own is sent free, and with no own one nothing is.
    HorseSeen copy;
    copy.address = 0x1000;
    copy.position = {2.0f, 0.0f, 0.0f};
    HorseSeen ours;
    ours.address = 0x2000;
    ours.position = {30.0f, 0.0f, 0.0f};
    std::vector<HorseSeen> seen{copy, ours};
    CoopRide::DropCopies(seen, CoopRide::CopyHorseActors());
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].address == 0x2000);
    std::vector<HorseSeen> only_copy{copy};
    CoopRide::DropCopies(only_copy, CoopRide::CopyHorseActors());
    CoopRide::Rider rider;
    CHECK_FALSE(rider.Tick(false, Vec3{0.0f, 0.0f, 0.0f}, Yaw(0.0f), only_copy, 1'000'000, true).has_value());
    CHECK_FALSE(rider.Free());  // OurEponaOut stays "not on our list": the rescue is not fooled either
    // Riding with only the copy near (never expected: a copy is not ridable by us): no PLAYER_RIDE names it.
    CHECK_FALSE(rider.Tick(true, Vec3{0.0f, 0.0f, 0.0f}, Yaw(0.0f), only_copy, 1'100'000, true).has_value());
    CoopRide::SetCopyHorseActors({});
    CHECK_FALSE(CoopRide::IsCopyHorse(0x1000));
}

TEST_CASE("native-seat P1: a copy the horse manager linked is deleted and not made again until the next ride") {
    CoopRide::Rider rider;
    const Vec3 there{10.0f, 0.0f, 10.0f};
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = {10.0f, -1.0f, 10.3f};
    auto sent = rider.Tick(true, there, Yaw(0.0f), {horse}, 5'000'000);
    REQUIRE(sent);
    const std::optional<std::string> scene = std::string("HyruleField");
    CoopRide::Rides rides;
    rides.SetNative(true);
    rides.Receive(Relayed(*sent), 5'000'000);
    const auto first = rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 5'010'000);
    REQUIRE(first.size() == 1);
    (void)rides.Changes();
    CoopRide::RefuseCopyHorse(0x1000);
    CoopRide::RefuseCopyHorse(0x1000);  // once
    const auto refused = CoopRide::TakeRefusedCopyHorses();
    REQUIRE(refused.size() == 1);
    CHECK(refused[0].actor == 0x1000);
    CHECK_FALSE(refused[0].unlockable);
    CHECK(CoopRide::TakeRefusedCopyHorses().empty());
    rides.Refuse(2);
    CHECK(rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 5'020'000).empty());
    rides.Receive(Relayed(*sent), 5'030'000);  // the same ride goes on: still none
    CHECK(rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 5'040'000).empty());
    const auto changes = rides.Changes();
    REQUIRE(changes.size() == 2);
    CHECK(changes[0].find("linked by our horse manager") != std::string::npos);
    CHECK(changes[1] == "P2 off the horse (copy deleted)");
    // Off, then a new ride: a new key, made again.
    proto::PlayerRide off;
    rides.Receive(Relayed(off), 6'000'000);
    rides.Receive(Relayed(*sent), 6'100'000);
    const auto again = rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 6'110'000);
    REQUIRE(again.size() == 1);
    CHECK(again[0].key != first[0].key);
}

TEST_CASE("native-seat P1: the copy's brain is held with the switch, and the director makes the real horse (source)") {
    auto read = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    const std::string objects = read("/../lichii/hook/coop_objects.cpp");
    CHECK(objects.find("for (const u64 horse : CoopRide::CopyHorseActors())") != std::string::npos);
    // enemy-sync P7 removed the enemies' AI hold: only the horse copies are held, with the seat switch.
    CHECK(objects.find("TheMover().Hold(std::move(held), CoopHold::MasksFor(1))") != std::string::npos);
    CHECK(read("/../lichii/hook/coop_svc.cpp").find("EnvOn(\"LICHII_COOP_HORSE_SEAT\")") != std::string::npos);
    CHECK(read("/../hookshot/src/coop_hookshot.cpp").find("EnvOn(\"LICHII_COOP_HORSE_SEAT\")") != std::string::npos);
    CHECK(read("/../lichii/hook/coop_spawn.cpp").find("StandInOnly(copy.actor) && !copy.real") != std::string::npos);
    CHECK(read("/../lichii/hook/coop_hook.cpp").find("asker.SetCopies(CoopRide::CopyHorseActors())") !=
          std::string::npos);
}

// design-epona-native-seat-0144 P2 (guard layer (b), the emulator's cave): each of the three horse functions' first word
// branches to its cave entry; a horse in the table returns at once (before the last-ridden link main+0x2bc440 at
// main+0x329f0f8), any other runs the moved word and goes on at the function's second word.
TEST_CASE("native-seat P2: the horse guard cave returns for a copy before the game's link and goes on for any other") {
    namespace hg = CoopHorseGuard;
    auto word = [](std::size_t at) {
        return std::uint32_t(hg::kCave[at]) | std::uint32_t(hg::kCave[at + 1]) << 8 |
               std::uint32_t(hg::kCave[at + 2]) << 16 | std::uint32_t(hg::kCave[at + 3]) << 24;
    };
    auto branch_target = [](std::uint32_t w, std::uint64_t pc) {
        std::int64_t imm = std::int64_t(w & 0x3ffffff);
        if ((imm & 0x2000000) != 0) imm -= 0x4000000;
        return std::uint64_t(std::int64_t(pc) + imm * 4);
    };
    constexpr std::uint32_t kRet = 0xd65f03c0, kPacibsp = 0xd503237f;
    CHECK(hg::kCaveOffset > 0x3c46780 + 8);  // after the pause counters' ring pointer
    CHECK(hg::kCaveOffset + hg::kCave.size() <= hg::kTableOffset);
    CHECK(hg::kTableOffset + hg::kTableSize <= 0x3c47000);  // CoopSvc::kCaveEnd: rodata
    for (const hg::Entry& e : hg::kEntries) {
        const std::uint32_t hook = hg::HookWord(e);
        CHECK((hook & 0xfc000000u) == 0x14000000u);  // b, not bl: LR stays the caller's
        CHECK(branch_target(hook, e.offset) == e.cave);
        const std::size_t base = e.cave - hg::kCaveOffset;
        // Every entry: the table's address (adr x10 to kTableOffset after the linker's relax), then the scan.
        const std::uint32_t adr = word(base + 8);
        REQUIRE((adr & 0x9f00001fu) == 0x1000000au);
        const std::int64_t lo = (adr >> 29) & 3, hi = (adr >> 5) & 0x7ffff;
        CHECK(e.cave + 8 + std::uint64_t((hi << 2) | lo) == hg::kTableOffset);
        // The end: a hit's ret, then the moved word and the branch to the function's second word.
        // (the branch on: the last word of entries A and C, the one before B's ret; the rest of each 64 is nops)
        const std::size_t last = base + (e.original == kPacibsp ? 0x34 : 0x30);
        const std::uint32_t tail = word(last);
        CHECK((tail & 0xfc000000u) == 0x14000000u);
        CHECK(branch_target(tail, hg::kCaveOffset + last) == e.offset + 4);
        if (e.original == kPacibsp) {
            CHECK(word(last - 4) == kPacibsp);
            CHECK(word(last - 8) == kRet);  // a hit returns before the pacibsp (nothing signed, nothing pushed)
        } else {
            CHECK(word(last - 4) == 0xb4000041u);  // cbz x1, +8 (to the ret): the moved cbz x1 to a bare ret
            CHECK(word(last + 4) == kRet);
        }
    }
    CHECK(hg::kEntries[0].offset == 0x329f0c0);  // before main+0x329f0f8's bl main+0x2bc440 (the mgr+0xa0 link)
    // The horse read: x1 for the first two, [x0+0x18] for the register.
    CHECK(word(0x00) == 0xaa0103e9u);  // mov x9, x1
    CHECK(word(0x40) == 0xaa0103e9u);
    CHECK(word(0x80) == 0xf9400c09u);  // ldr x9, [x0, #0x18]
    // The table: count, then the horses (0 and past kMaxHorses left out).
    std::vector<std::uint64_t> horses{0x1000, 0, 0x2000};
    for (int i = 0; i < 10; ++i) horses.push_back(0x3000 + i);
    const auto t = hg::Table(horses);
    std::uint32_t count = 0;
    std::memcpy(&count, t.data(), 4);
    CHECK(count == hg::kMaxHorses);
    std::uint64_t first = 0, second = 0;
    std::memcpy(&first, t.data() + 8, 8);
    std::memcpy(&second, t.data() + 16, 8);
    CHECK(first == 0x1000);
    CHECK(second == 0x2000);
    CHECK(hg::Table({})[0] == 0);
}

TEST_CASE("native-seat P2: the guard is patched with the switch and its table written each game frame (source)") {
    auto read = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    const std::string svc = read("/../lichii/hook/coop_svc.cpp");
    CHECK(svc.find("if (EnvOn(\"LICHII_COOP_HORSE_SEAT\")) {\n        namespace hg = CoopHorseGuard;") != std::string::npos);
    CHECK(read("/../lichii/hook/coop_objects.cpp").find("CoopHorseGuard::Table(CoopRide::CopyHorseActors())") !=
          std::string::npos);
}

// design-epona-native-seat-0144 P3: the rider's Link copy is seated on their horse copy by the game's own ride call.
// Before: the puppet was put at a seat offset by us (floating), and nothing kept the horse under a Rider.
TEST_CASE("native-seat P3: the game's ride call seats the copy (Rider, cell, mode 1, seat 0, the GOT's arg), off mode 3") {
    namespace st = CoopLiftPlayer::seat;
    const auto ride = CoopPuppet::HorseRideArgs(0x80020000, 0x5000, 0x6000, false, 0x7000);
    CHECK(ride.function == 0x80020000 + st::kRide);
    CHECK(st::kRide == 0x2e9d5c0);
    CHECK(ride.x[0] == 0x5000);  // the copy's own Rider ([[actor+0x270]+0x3a8])
    CHECK(ride.x[1] == 0x6000);  // the link cell naming the horse copy
    CHECK(ride.x[2] == 1);
    CHECK(ride.x[3] == 0);
    CHECK(ride.x[4] == 0x7000);  // [main+0x4c7e618], as every caller of the ride passes
    CHECK(st::kRideArgGot == 0x4c7e618);
    // fix-epona-seat-p3-drop-0144: mode 3 is a third RIDE kind, never a get-off; the game's get-off is
    // main+0x11de7d0(Rider, 1, 1) (with state 1 it frees the seat, clears rider+0x20, state 0).
    const auto off = CoopPuppet::HorseRideArgs(0x80020000, 0x5000, 0x6000, true, 0x7000);
    CHECK(off.function == 0x80020000 + 0x11de7d0);
    CHECK(off.x[0] == 0x5000);
    CHECK(off.x[1] == 1);
    CHECK(off.x[2] == 1);
    CHECK(off.x[3] == 0);
    CHECK(off.x[4] == 0);
}

TEST_CASE("native-seat P3: SeatRide's steps: bind, one call, no unbind while pending, off before the unbind") {
    using Do = CoopLiftPlayer::SeatRide::Do;
    CoopLiftPlayer::SeatRide s;
    // Our cutscene (busy): no first step.
    CHECK(s.Frame(true, false, false, true, true) == Do::nothing);
    CHECK(s.Frame(true, false, false) == Do::bind);
    CHECK(s.Frame(true, false, false) == Do::ride);
    // Pending (the Rider not idle): no second call, and an end now waits (never an unbind under a pending Rider).
    CHECK(s.Frame(true, false, false, false) == Do::nothing);
    CHECK(s.Frame(false, false, false, false) == Do::nothing);
    CHECK(s.Bound());
    CHECK(s.HoldsDelete());  // the copy's delete waits too
    // It lands while the ride is wanted again: mounted, held.
    CHECK(s.Frame(true, true, true, false) == Do::nothing);
    CHECK(s.Mounted());
    // The ride is over (off heard): the game's get-off, then the unbind once idle and riding nothing.
    CHECK(s.Frame(false, true, true, false) == Do::get_off);
    CHECK(s.Frame(false, true, true, false) == Do::nothing);
    CHECK(s.Frame(false, false, false, false) == Do::nothing);  // not idle yet: no unbind
    CHECK(s.Frame(false, false, false, true) == Do::unbind);
    CHECK(s.GotOff());
    CHECK_FALSE(s.Bound());
    CHECK_FALSE(s.HoldsDelete());
}

TEST_CASE("native-seat P3: the horse copy stays under a seated rider after the ride ends, until the seat lets go") {
    CoopRide::Rider rider;
    const Vec3 there{10.0f, 0.0f, 10.0f};
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = {10.0f, -1.0f, 10.3f};
    auto sent = rider.Tick(true, there, Yaw(0.0f), {horse}, 5'000'000);
    REQUIRE(sent);
    const std::optional<std::string> scene = std::string("HyruleField");
    CoopRide::Rides rides;
    rides.SetNative(true);
    rides.Receive(Relayed(*sent), 5'000'000);
    const auto on = rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 5'010'000);
    REQUIRE(on.size() == 1);
    REQUIRE(rides.RiddenKeys().count(2) == 1);
    CHECK(rides.RiddenKeys().at(2) == on[0].key);  // the seat's horse (CoopPuppet::SetHorseRideHost)
    (void)rides.Changes();
    // Off heard while P2's Link copy is still seated (bit 2): the same copy, where it was drawn; not a ridden one.
    proto::PlayerRide off;
    rides.Receive(Relayed(off), 5'100'000);
    rides.SetSeated(1u << 2);
    const auto kept = rides.Plan(scene, false, {Rider(there, Yaw(0.0f), "Wait")}, kP2Live, 5'110'000);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0].key == on[0].key);
    CHECK(kept[0].real);
    CHECK(Near(kept[0].position, on[0].position));
    CHECK(rides.RiddenKeys().empty());  // the seat's host is 0 now: the game's get-off is asked
    // Our cutscene or their puppet gone: still kept while seated.
    CHECK(rides.Plan(scene, true, {}, 0, 5'120'000).size() == 1);
    const auto changes = rides.Changes();
    REQUIRE_FALSE(changes.empty());
    CHECK(changes[0].find("stays until their Link copy is off its seat") != std::string::npos);
    // The seat let go (unbind): the copy goes.
    rides.SetSeated(0);
    CHECK(rides.Plan(scene, false, {Rider(there, Yaw(0.0f), "Wait")}, kP2Live, 5'130'000).empty());
    CHECK(rides.Changes() == std::vector<std::string>{"P2 off the horse (copy deleted)"});
    // Switch off (the stand-in): the seat is never bound, nothing is kept.
    CoopRide::Rides off_rides;
    off_rides.Receive(Relayed(*sent), 6'000'000);
    REQUIRE(off_rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 6'010'000).size() == 1);
    CHECK_FALSE(off_rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, 6'020'000)[0].real);
}

TEST_CASE("native-seat P3: the director seats only with the switch, writes no place while seated, deletes after (source)") {
    auto read = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    const std::string src = read("/../lichii/hook/coop_puppet.cpp");
    // No place of ours while the cell is bound (the 'left' rule returns before the place write).
    CHECK(src.find("slot.grab_ride.Bound() || slot.horse_ride.Bound();") != std::string::npos);
    // Off before delete: the call first, then the delete waits for the unbind (bounded).
    const auto call = src.find("if (auto c = HorseRideCall(slot, guest, going)) return c;");
    const auto hold = src.find("if (going && slot.horse_ride.HoldsDelete()) return std::nullopt;");
    REQUIRE(call != std::string::npos);
    REQUIRE(hold != std::string::npos);
    CHECK(call < hold);
    // Switch off: no host is ever set (the ride module publishes hosts only with native copies), so no read or call.
    const std::string ride = read("/../lichii/hook/coop_ride.cpp");
    CHECK(ride.find("if (rides_.Native()) {\n            const auto live = CoopSpawn::TheDirector().Live();\n            for (const auto& [number, key] : rides_.RiddenKeys())") != std::string::npos);
    // design-epona-p4-fail-0144 P3: a real Player's slot only, and no input for it while its seat is bound.
    CHECK(src.find("if (!RemoteNative(slot) || slot.actor == 0 || slot.block == 0 || player == 0 ||") != std::string::npos);
    const std::string input = read("/../lichii/hook/coop_native_player_game.cpp");
    CHECK(input.find("slot.parked || slot.horse_seated ||") != std::string::npos);
    CHECK(src.find("const auto step = slot.horse_ride.Frame(want, riding_host, riding_any, rider_state == 0, input_.local_event);") != std::string::npos);
}

// rca-epona-seat-rider-floats-0144: the seated copy plays its player's horse command with Animate's own steps (one
// shared helper), from Next's native branch after NativeStill, only while it is mounted (switch off: never).
TEST_CASE("rider-floats: the horse command is played from Next's native branch only while mounted, with Animate's steps (source)") {
    auto read = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    const std::string src = read("/../lichii/hook/coop_puppet.cpp");
    const auto still = src.find("if (auto c = NativeStill(slot, guest)) return c;");
    const auto pose = src.find("if (auto c = HorsePoseCall(slot, t, guest, now_ms)) return c;");
    const auto move = src.find("if (slot.body_move) return Move(slot, guest);", still);
    REQUIRE(still != std::string::npos);
    REQUIRE(pose != std::string::npos);
    CHECK(still < pose);
    CHECK(pose < move);
    // Mounted only (slot.horse_mounted is never true with the switch off, in Solo or idle co-op).
    const auto def = src.find("std::optional<Call> Director::HorsePoseCall(");
    REQUIRE(def != std::string::npos);
    CHECK(src.find("if (!slot.horse_mounted) return std::nullopt;", def) < src.find("\n}\n", def));
    // One play path: Animate and HorsePoseCall both end in PlayFollow (no copy of the play request).
    std::size_t n = 0;
    for (auto at = src.find("return PlayFollow(slot, "); at != std::string::npos; at = src.find("return PlayFollow(slot, ", at + 1)) ++n;
    CHECK(n == 2);
    std::size_t requests = 0;
    for (auto at = src.find("c.function = input_.main_base + addr::kPlayAs;"); at != std::string::npos;
         at = src.find("c.function = input_.main_base + addr::kPlayAs;", at + 1)) ++requests;
    CHECK(requests == 2);  // (Animate's and the carrier's lift-up: no third)
}

// design-epona-p4-fail-0144 P3 (c): the game's own horse only under a player shown by their real Player.
TEST_CASE("native-seat P3: a player shown by a pack puppet keeps the stand-in, chosen per player") {
    CoopRide::Rider rider;
    const Vec3 there{10.0f, 0.0f, 10.0f};
    HorseSeen horse;
    horse.address = 0x1;
    horse.position = {10.0f, -1.0f, 10.3f};
    const auto sent = rider.Tick(true, there, Yaw(0.0f), {horse}, 5'000'000);
    REQUIRE(sent);
    const std::optional<std::string> scene = std::string("HyruleField");
    CoopRide::Rides rides;
    rides.SetNative(true);
    rides.SetSeatPlayers(1u << 3);  // (P3 has a real Player here, P2 only a puppet)
    rides.Receive(Relayed(*sent), 5'000'000);
    const auto plan = [&](std::uint64_t now) { return rides.Plan(scene, false, {Rider(there, Yaw(0.0f))}, kP2Live, now); };
    const auto puppet = plan(5'010'000);
    REQUIRE(puppet.size() == 1);
    CHECK_FALSE(puppet[0].real);
    CHECK_FALSE(puppet[0].setter);
    CHECK(rides.StandInKey(puppet[0].key));  // never held, locked or refused as a horse of the game's
    CHECK(rides.RiddenKeys().empty());       // no seat asked
    auto changes = rides.Changes();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].find("CoopRide_Epona") != std::string::npos);
    // Their real Player is here now: the game's horse, as a new copy.
    rides.SetSeatPlayers(1u << 2);
    const auto real = plan(5'020'000);
    REQUIRE(real.size() == 1);
    CHECK(real[0].real);
    CHECK(real[0].setter);
    CHECK(real[0].key > puppet[0].key);
    CHECK_FALSE(rides.StandInKey(real[0].key));
    CHECK(rides.RiddenKeys().at(2) == real[0].key);
    // Seated, then their real Player is gone: the horse under the seat stays what it is until the seat lets go.
    rides.SetSeated(1u << 2);
    rides.SetSeatPlayers(0);
    const auto held = plan(5'030'000);
    REQUIRE(held.size() == 1);
    CHECK(held[0].real);
    CHECK(held[0].key == real[0].key);
    rides.SetSeated(0);
    const auto back = plan(5'040'000);
    REQUIRE(back.size() == 1);
    CHECK_FALSE(back[0].real);
    CHECK(back[0].key > real[0].key);
}


// build-epona-seat-ride-verb-b0-0144 (design-epona-seat-ride-verb-0144 B0): the read-only probe.
static_assert(CoopRideProbe::kActorComponents == CoopBossNative::addr::kActorComponents);
static_assert(CoopRideProbe::kComponentBsa == CoopBossNative::addr::kComponentBsa);
static_assert(CoopRideProbe::kBsaActionVerbs == CoopBossNative::addr::kBsaActionVerbs);
static_assert(CoopRideProbe::kComponentWork == CoopDbno::Body::addr::kComponentWork);
static_assert(CoopRideProbe::kComponentRider == CoopLiftPlayer::seat::kComponentRider);
static_assert(CoopRideProbe::kRiderState == CoopLiftPlayer::seat::kRiderState);

namespace {
struct ProbeMemory {
    std::map<std::uint64_t, std::vector<std::uint8_t>> cells;
    int reads = 0;
    template <class T>
    void Put(std::uint64_t at, T v) {
        std::vector<std::uint8_t> b(sizeof v);
        std::memcpy(b.data(), &v, sizeof v);
        cells[at] = b;
    }
    bool operator()(std::uint64_t at, void* out, std::size_t n) {
        ++reads;
        const auto it = cells.find(at);
        if (it == cells.end() || it->second.size() != n) return false;
        std::memcpy(out, it->second.data(), n);
        return true;
    }
};
}  // namespace

TEST_CASE("epona B0 probe: the five values read from the Player's table, work and Rider, nothing else") {
    namespace p = CoopRideProbe;
    ProbeMemory m;
    const std::uint64_t actor = 0x10000, table = 0x20000, bsa = 0x30000, work = 0x40000, rider = 0x50000;
    m.Put(actor + 0x270, table);
    m.Put(table + 0x188, bsa);
    m.Put(bsa + 0x54, std::int32_t{24});
    m.Put(table + 0x358, work);
    m.Put(work + 0x6d8 + 0x10, std::uint32_t{0x1234});
    m.Put(work + 0x710 + 0x10, p::kNoId);
    m.Put(work + 0xe58, std::uint32_t{0x81});
    m.Put(table + 0x3a8, rider);
    m.Put(rider + 0x38, std::uint32_t{1});
    auto read = [&m](std::uint64_t a, void* o, std::size_t n) { return m(a, o, n); };
    const p::ProbeValues v = p::ReadValues(read, actor);
    CHECK(v.verb == 24);
    CHECK(v.link_a == 0x1234u);
    CHECK(v.link_b == p::kNoId);
    CHECK(v.flags == 0x81u);
    CHECK(v.rider_state == 1u);
    CHECK(p::OursLine(v, 3.3f) ==
          "probe ours: main verb 24, link 6d8 id 0x1234, link 710 id -1, flag b0 1, rider state 1, horse 3.3 m");
    CHECK(p::WaitLine("P2", v) ==
          "horse seat: P2's copy waits beside their horse copy: main verb 24, link 6d8 id 0x1234, link 710 id -1, flag b0 1");
    CHECK(p::LinkFields(v) == ", link 6d8 id 0x1234, link 710 id -1, flag b0 1");
    // No actor, or an unread table: nothing read past it, every field '?'.
    m.reads = 0;
    const p::ProbeValues none = p::ReadValues(read, 0);
    CHECK(m.reads == 0);
    CHECK(none == p::ProbeValues{});
    CHECK(p::OursLine(none, std::nullopt) ==
          "probe ours: main verb ?, link 6d8 id ?, link 710 id ?, flag b0 ?, rider state ?, horse none");
    m.cells.erase(table + 0x358);  // no work: the links and flag unread, the verb and Rider still read
    const p::ProbeValues part = p::ReadValues(read, actor);
    CHECK(part.verb == 24);
    CHECK_FALSE(part.link_a);
    CHECK_FALSE(part.flags);
    CHECK(part.rider_state == 1u);
}

TEST_CASE("epona B0 probe: ours said on a change, else every 60 frames, only while near or riding, one a frame") {
    namespace p = CoopRideProbe;
    p::OursGate g;
    p::ProbeValues a;
    a.verb = 40;
    a.link_a = p::kNoId;
    CHECK(g.Due(1, true, a));        // first active frame
    CHECK_FALSE(g.Due(1, true, a));  // the same frame: never twice
    CHECK_FALSE(g.Due(2, true, a));
    CHECK_FALSE(g.Due(60, true, a));
    CHECK(g.Due(61, true, a));       // 60 frames on
    p::ProbeValues b = a;
    b.link_a = 7u;
    CHECK(g.Due(62, true, b));       // link 6d8 turned valid: at once
    b.verb = 24;
    CHECK_FALSE(g.Due(62, true, b)); // (the same frame: next one)
    CHECK(g.Due(63, true, b));
    CHECK_FALSE(g.Due(64, false, b));  // away and on foot: nothing
    CHECK(g.Due(65, true, b));         // back near: said again at once
}

TEST_CASE("epona B0 probe: switch off: neither line, no read (source)") {
    auto read = [](const char* rel) {
        std::string path = std::string(COOP_TEST_SOURCE_DIR) + rel;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        REQUIRE(f != nullptr);
        std::string s;
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
        return s;
    };
    // Ours: the probe runs only inside rides_.Native() (HorseSeatOn), from one place.
    const std::string ride = read("/../lichii/hook/coop_ride.cpp");
    const std::string call = "if (rides_.Native()) {\n            ProbeOurs(system.ApplicationMemory(), main_base, own_position, riding);\n        }";
    const auto at = ride.find(call);
    REQUIRE(at != std::string::npos);
    CHECK(ride.find("ProbeOurs(system", at + call.size()) == std::string::npos);
    CHECK(ride.find("rides_.SetNative(HorseSeatOn());") < at);
    // Theirs: every probe read sits in HorseRideCall after its switch-off return (no host asked and none bound).
    const std::string src = read("/../lichii/hook/coop_puppet.cpp");
    const auto fn = src.find("std::optional<Call> Director::HorseRideCall(");
    REQUIRE(fn != std::string::npos);
    const auto off = src.find("if (asked == 0 && !slot.horse_ride.Bound()) {", fn);
    REQUIRE(off != std::string::npos);
    const auto end = src.find("\n}\n", fn);
    std::size_t first = std::string::npos, count = 0;
    for (auto p = src.find("CoopRideProbe::ReadValues(", 0); p != std::string::npos;
         p = src.find("CoopRideProbe::ReadValues(", p + 1)) {
        ++count;
        if (first == std::string::npos) first = p;
        CHECK(p > off);
        CHECK(p < end);
    }
    CHECK(count == 3);  // the wait line, the ride-call line, the seat line
    CHECK(src.find("if (slot.horse_wait_frames % CoopRideProbe::kWaitEvery == 0) {", off) < first + 1);
}
