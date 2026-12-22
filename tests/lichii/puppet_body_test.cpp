// Tests for the rule that moves a copy's body (lichii/hook/coop_puppet_body.h, native puppets phase 1).
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>

#include "coop_platform_carry.h"
#include "coop_puppet_body.h"

using CoopPuppetBody::Capsule;
using CoopPuppetBody::Carry;
using CoopPuppetBody::Command;
using CoopPuppetBody::Drive;
using CoopPuppetBody::Input;
using CoopPuppetBody::Kind;
using CoopPuppetBody::Pose;
using CoopPuppetBody::PoseHistory;
using CoopPuppetBody::Vec3;

namespace {

constexpr float kDt = 1.0f / 30.0f;

Input At(const Vec3& body, const Vec3& place, const Vec3& velocity = {}, bool channel = true) {
    Input in;
    in.body = body;
    in.place = place;
    in.velocity = velocity;
    in.dt = kDt;
    in.speed_channel = channel;
    return in;
}

}  // namespace

TEST_CASE("puppet body: which of the pack's actors have a body") {
    using CoopPuppetBody::PackBodyActors;
    using Names = std::vector<std::string>;
    // --puppet-body: every copy has one.
    CHECK(PackBodyActors(R"({"actors": [{"actor": "CoopPuppet_Child", "from": "Player_Child", "body": {"a": 1}},
        {"actor": "CoopPuppet_Adult", "body": {"b": 2}}], "body": true})") ==
          Names{"CoopPuppet_Child", "CoopPuppet_Adult"});
    // --puppet-pvp alone: the pack's own "body" is false and only the _Pvp copies have one (build.py gives an
    // actor without a body {}); the same slot places them, so they are moved by the rule too.
    CHECK(PackBodyActors(R"({"actors": [{"actor": "CoopPuppet_Child", "body": {}},
        {"actor": "CoopPuppet_Child_Pvp", "body": {"Phive/x": 40}}, {"actor": "CoopPuppet_Adult", "body": { }}],
        "perception": true, "body": false})") == Names{"CoopPuppet_Child_Pvp"});
    // The pack's own switch after the last actor is no actor's body; a pack from before bodies has none.
    CHECK(PackBodyActors(R"({"actors": [{"actor": "CoopPuppet_Child", "members": []}], "body": true})").empty());
    CHECK(PackBodyActors(R"({"actors": [{"actor": "CoopPuppet_Child", "body": null}], "body": false})").empty());
    CHECK(PackBodyActors(R"({"tool": "tools/puppet_pack"})").empty());
    CHECK(PackBodyActors(R"({"actors": [{"actor": )").empty());
}

TEST_CASE("puppet body: a body where it should be is left alone") {
    Drive d;
    const Command c = d.Step(At({1, 2, 3}, {1, 2, 3}));
    CHECK(c.kind == Kind::rest);
    // Within the rest distance and no turn: still rest, with or without a speed channel.
    CHECK(d.Step(At({1, 2, 3}, {1.001f, 2, 3})).kind == Kind::rest);
    CHECK(d.Step(At({1, 2, 3}, {1.001f, 2, 3}, {}, false)).kind == Kind::rest);
    // Turned on the spot: the physics is told.
    Input turn = At({1, 2, 3}, {1, 2, 3}, {}, false);
    turn.turned = 0.1f;
    CHECK(d.Step(turn).kind == Kind::warp);
    // About to move (the samples have a speed): not rest.
    CHECK(d.Step(At({1, 2, 3}, {1, 2, 3}, {3, 0, 0})).kind == Kind::drive);
}

TEST_CASE("puppet body: without a speed channel every move is the game's own setter") {
    Drive d;
    const Command c = d.Step(At({0, 0, 0}, {0.2f, 0, 0}, {6, 0, 0}, false));
    CHECK(c.kind == Kind::warp);
    CHECK(c.place[0] == doctest::Approx(0.2f));
    CHECK(c.velocity[0] == 0.0f);
}

TEST_CASE("puppet body: the speed takes the body to the place and never past the cap") {
    Drive d;
    // Following a walk at 6 m/s with a 0.1 m gap: the samples' speed plus the gain's share of the gap.
    const Command c = d.Step(At({0, 0, 0}, {0.1f, 0, 0}, {6, 0, 0}));
    REQUIRE(c.kind == Kind::drive);
    CHECK(c.velocity[0] == doctest::Approx(6.0f + 0.1f * CoopPuppetBody::kGain / kDt));
    CHECK(c.velocity[1] == 0.0f);
    // A body driven so closes the gap and holds it closed (no growing overshoot).
    Drive e;
    Vec3 body{0, 0, 0};
    Vec3 place{0.3f, 0, 0};
    for (int i = 0; i < 60; ++i) {
        const Command s = e.Step(At(body, place, {6, 0, 0}));
        REQUIRE(s.kind == Kind::drive);
        body[0] += s.velocity[0] * kDt;  // the solver moves it freely
        place[0] += 6.0f * kDt;          // the samples walk on
        CHECK(body[0] <= place[0] + 1e-3f);  // never ahead of the samples
    }
    CHECK(place[0] - body[0] < 0.005f);
    CHECK(place[0] - body[0] > -0.005f);
    // The cap.
    const Command fast = Drive{}.Step(At({0, 0, 0}, {1.4f, 0, 0}, {30, 0, 0}));
    REQUIRE(fast.kind == Kind::drive);
    CHECK(CoopPuppetBody::Length(fast.velocity) == doctest::Approx(CoopPuppetBody::kMaxSpeed));
}

TEST_CASE("puppet body: falls and knock-back are followed, never simulated") {
    // The samples fall at 12 m/s: the speed handed on is theirs (down), with no gravity of ours added.
    Drive d;
    const Command c = d.Step(At({0, 10, 0}, {0, 10, 0}, {2, -12, 0}));
    REQUIRE(c.kind == Kind::drive);
    CHECK(c.velocity[0] == doctest::Approx(2.0f));
    CHECK(c.velocity[1] == doctest::Approx(-12.0f));
}

TEST_CASE("puppet body: warps") {
    Drive d;
    // A scene's spawn point / a teleport (the director says the place jumped).
    Input jump = At({0, 0, 0}, {0.5f, 0, 0}, {1, 0, 0});
    jump.jump = true;
    CHECK(d.Step(jump).kind == Kind::warp);
    // A long gap is never closed by speed.
    CHECK(d.Step(At({0, 0, 0}, {5, 0, 0}, {1, 0, 0})).kind == Kind::warp);
    // The body's place not read: put, not driven.
    Input unread = At({0, 0, 0}, {0.1f, 0, 0});
    unread.body.reset();
    CHECK(d.Step(unread).kind == Kind::warp);
    // A stalled frame: no speed is made from its time.
    Input stall = At({0, 0, 0}, {0.1f, 0, 0}, {3, 0, 0});
    stall.dt = 0.5f;
    CHECK(d.Step(stall).kind == Kind::warp);
    // A place that is no number: nothing is sent.
    Input bad = At({0, 0, 0}, {std::nanf(""), 0, 0});
    CHECK(d.Step(bad).kind == Kind::rest);
}

TEST_CASE("puppet body: a body held back by this game alone is warped past it") {
    Drive d;
    const Vec3 body{0, 0, 0};  // the solver never lets it move (a block only we have)
    int warped_at = -1;
    for (int i = 0; i < 20 && warped_at < 0; ++i) {
        const Command c = d.Step(At(body, {0.8f, 0, 0}));
        if (c.kind == Kind::warp) {
            warped_at = i;
        } else {
            CHECK(c.kind == Kind::drive);
        }
    }
    CHECK(warped_at == CoopPuppetBody::kHeldFrames - 1);
    // A small steady lag (a contact it leans on) is not that: never warped.
    Drive e;
    for (int i = 0; i < 60; ++i) {
        CHECK(e.Step(At({0, 0, 0}, {0.3f, 0, 0})).kind == Kind::drive);
    }
}

TEST_CASE("puppet body: bodies that only touch are left to the game") {
    // Our Link stands on a copy (his feet a few millimetres in its top) or leans on it: no place of ours
    // moves the copy from under him, or it would sink a little every frame.
    const Capsule ours = CoopPuppetBody::LinkBody({0, 1.16f, 0}, true);
    float moved = 1.0f;
    Vec3 p = CoopPuppetBody::Yield(CoopPuppetBody::LinkBody({0, 0, 0}, false), ours, &moved);
    CHECK(p[1] == 0.0f);
    CHECK(moved == 0.0f);
    p = CoopPuppetBody::Yield(CoopPuppetBody::LinkBody({0.56f, 1.16f, 0}, false), ours, &moved);
    CHECK(p[0] == doctest::Approx(0.56f));
    CHECK(moved == 0.0f);
    // The sizes are the game's own (child 0.23 x 1.17, adult 0.35 x 1.68), by the actor's name.
    CHECK(CoopPuppetBody::AdultName("CoopPuppet_Adult_Red_Pvp"));
    CHECK_FALSE(CoopPuppetBody::AdultName("CoopPuppet_Child"));
    CHECK(CoopPuppetBody::LinkBody({}, false).height == doctest::Approx(1.17f));
    // Deep by lag (their Link walked where ours stands): out sideways until they touch.
    p = CoopPuppetBody::Yield(CoopPuppetBody::LinkBody({0.3f, 1.16f, 0}, false), ours, &moved);
    CHECK(p[0] == doctest::Approx(0.58f));
    CHECK(moved == doctest::Approx(0.28f));
}

TEST_CASE("puppet body: a copy is never put inside our own Link") {
    const Capsule ours{{0, 0, 0}, 0.3f, 1.2f};
    float moved = 0.0f;
    // Apart: untouched.
    Vec3 p = CoopPuppetBody::Yield({{1, 0, 0}, 0.3f, 1.2f}, ours, &moved);
    CHECK(p[0] == doctest::Approx(1.0f));
    CHECK(moved == 0.0f);
    // Side by side and overlapping by lag: moved out along the line between them, no further.
    p = CoopPuppetBody::Yield({{0.4f, 0, 0}, 0.3f, 1.2f}, ours, &moved);
    CHECK(p[0] == doctest::Approx(0.6f));
    CHECK(p[1] == 0.0f);
    CHECK(moved == doctest::Approx(0.2f));
    p = CoopPuppetBody::Yield({{0, 0, -0.4f}, 0.3f, 1.2f}, ours);
    CHECK(p[2] == doctest::Approx(-0.6f));
    // Our Link stands on the copy and it rises a little into him: it stays under his feet (he is
    // not thrown off sideways).
    const Capsule on_top{{0.05f, 1.15f, 0}, 0.3f, 1.2f};
    p = CoopPuppetBody::Yield({{0, 0, 0}, 0.3f, 1.2f}, on_top, &moved);
    CHECK(p[0] == 0.0f);
    CHECK(p[1] == doctest::Approx(-0.05f));
    CHECK(moved == doctest::Approx(0.05f));
    // The copy stands on our Link's head and sinks a little: it stays on his head.
    p = CoopPuppetBody::Yield({{0, 1.1f, 0}, 0.3f, 1.2f}, ours);
    CHECK(p[1] == doctest::Approx(1.2f));
    // Exactly the same spot: one fixed side, a full step out.
    p = CoopPuppetBody::Yield({{0, 0, 0}, 0.3f, 1.2f}, ours);
    CHECK(p[0] == doctest::Approx(0.6f));
    // Our Link standing cleanly on the copy's head: untouched (he can stand there).
    p = CoopPuppetBody::Yield({{0, 0, 0}, 0.3f, 1.2f}, {{0, 1.2f, 0}, 0.3f, 1.2f}, &moved);
    CHECK(p[1] == 0.0f);
    CHECK(moved == 0.0f);
}

TEST_CASE("puppet body: row 384: the copy of our carrier is never our Link's floor") {
    // rc4 A: our carried Link stood on the carrier copy ('Slide' the whole carry) and every throw's Fall landed on it
    // after 2 frames. With floor_ok false the copy steps aside, away from our Link, instead of staying under him.
    const Capsule carrier = CoopPuppetBody::LinkBody({0, 0, 0}, false);  // child: 0.23 x 1.17
    float moved = 0.0f;
    // Held in the hands, his feet just over the carrier's head, 0.15 m ahead: out sideways, back from him.
    const Capsule held = CoopPuppetBody::LinkBody({0.15f, 1.2f, 0}, false);
    Vec3 p = CoopPuppetBody::Yield(carrier, held, &moved, false);
    CHECK(p[0] == doctest::Approx(-0.31f));
    CHECK(p[1] == 0.0f);
    CHECK(moved == doctest::Approx(0.31f));
    // The same place with the floor allowed (anyone else's copy): left alone, he may stand on it (touching only).
    p = CoopPuppetBody::Yield(carrier, held, &moved);
    CHECK(p[0] == 0.0f);
    CHECK(moved == 0.0f);
    // Standing on it, a little into it: aside, not down under his feet.
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0.1f, 1.12f, 0}, false), &moved, false);
    CHECK(p[1] == 0.0f);
    CHECK(p[0] == doctest::Approx(-0.36f));
    // Falling onto it from 0.4 m over its head (thrown straight up): aside before he lands.
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0.1f, 1.57f, 0}, false), &moved, false);
    CHECK(p[0] == doctest::Approx(-0.36f));
    // Well over it (more than kNotFloorM) or beside it with no overlap: untouched.
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0.1f, 1.8f, 0}, false), &moved, false);
    CHECK(p[0] == 0.0f);
    CHECK(moved == 0.0f);
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0.6f, 0, 0}, false), &moved, false);
    CHECK(p[0] == 0.0f);
    // Landed beside it on the ground, overlapping by lag: out sideways as for any copy.
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0.3f, 0, 0}, false), &moved, false);
    CHECK(p[0] == doctest::Approx(-0.16f));
    // Our Link under it (it fell on his head): it stays on his head as for any copy.
    p = CoopPuppetBody::Yield(carrier, CoopPuppetBody::LinkBody({0, -1.1f, 0}, false), &moved, false);
    CHECK(p[1] == doctest::Approx(0.07f));
}

TEST_CASE("puppet body: row 399: the carrier's copy is not our Link's floor while he is HELD either") {
    // rc5 B: held, our Link's game played 'Wait'/'Land' (he stood on the carrier copy, B 4674/4971) and every throw's
    // Fall became Land 2 frames later (B 4821): 06ca0c171 took the floor away only once he was thrown, a frame late.
    // FloorOk is false for the carrier for the whole carry (SetOurCarrier: from the yes to the landing, held or not).
    CHECK_FALSE(CoopPuppetBody::FloorOk(1, 1));  // held by player 1, player 1's copy: never his floor
    CHECK(CoopPuppetBody::FloorOk(1, 2));        // anyone else's copy: as before
    CHECK(CoopPuppetBody::FloorOk(0, 1));        // not carried: as before
    CHECK(CoopPuppetBody::FloorOk(0, 0));
    // rc5's held place (B 4679/4804): the hands 1.33 m over the ground, so his feet 0.16 m over the child carrier's
    // head (1.17 m), 0.3 m in front: before the throw the copy is already out from under him, back, away from him.
    const Capsule carrier = CoopPuppetBody::LinkBody({0, 0, 0}, false);
    const Capsule held = CoopPuppetBody::LinkBody({0.3f, 1.33f, 0}, false);
    float moved = 0.0f;
    const Vec3 p = CoopPuppetBody::Yield(carrier, held, &moved, CoopPuppetBody::FloorOk(1, 1));
    CHECK(p[0] == doctest::Approx(-0.16f));  // 0.46 radii - 0.3 apart: they only touch, side by side
    CHECK(p[1] == 0.0f);
    CHECK(moved == doctest::Approx(0.16f));
    // An adult carrier (0.35 x 1.68): the same rule, aside by its own radius.
    const Capsule adult = CoopPuppetBody::LinkBody({0, 0, 0}, true);
    const Vec3 a = CoopPuppetBody::Yield(adult, CoopPuppetBody::LinkBody({0.3f, 1.8f, 0}, false), &moved, false);
    CHECK(a[0] == doctest::Approx(-0.28f));
    CHECK(a[1] == 0.0f);
}

TEST_CASE("puppet body: a place on a platform is carried by our own platform") {
    // The platform slid 2 m and rose 1 m since the sample: the place went with it.
    Vec3 p = Carry({{10, 0, 10}, 0.0f}, {{12, 1, 10}, 0.0f}, {10.5f, 0.2f, 9.5f});
    CHECK(p[0] == doctest::Approx(12.5f));
    CHECK(p[1] == doctest::Approx(1.2f));
    CHECK(p[2] == doctest::Approx(9.5f));
    // A turning floor: a quarter turn about its middle (x to -z for a positive yaw).
    const float quarter = 1.5707963f;
    p = Carry({{0, 0, 0}, 0.0f}, {{0, 0, 0}, quarter}, {1, 0.5f, 0});
    CHECK(p[0] == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(p[1] == doctest::Approx(0.5f));
    CHECK(p[2] == doctest::Approx(-1.0f));
    // A still platform carries nothing.
    p = Carry({{3, 3, 3}, 1.0f}, {{3, 3, 3}, 1.0f}, {4, 3, 5});
    CHECK(p[0] == doctest::Approx(4.0f));
    CHECK(p[2] == doctest::Approx(5.0f));
    // The rider's own walk: the platform's slide and swing taken out of their speed.
    const Vec3 v = CoopPuppetBody::RiderSpeed({2.5f, 1.0f, 0.0f}, {2, 1, 0}, {{0, 0, 0}, 0.0f}, 0.0f, {1, 0, 0});
    CHECK(v[0] == doctest::Approx(0.5f));
    CHECK(v[1] == doctest::Approx(0.0f));
    // Standing still 1 m out on a floor turning 1 rad/s: their world speed is all swing, none is walk.
    const Vec3 w = CoopPuppetBody::RiderSpeed({0, 0, -1.0f}, {}, {{0, 0, 0}, 0.0f}, 1.0f, {1, 0, 0});
    CHECK(CoopPuppetBody::Length(w) == doctest::Approx(0.0f));
}

TEST_CASE("puppet body: where a platform was when a sample was made") {
    PoseHistory<4> h;
    CHECK_FALSE(h.At(100).has_value());
    h.Push(100, {{0, 0, 0}, 0.0f});
    h.Push(200, {{2, 0, 0}, 1.0f});
    h.Push(200, {{9, 9, 9}, 9.0f});  // not newer: dropped
    REQUIRE(h.At(150).has_value());
    CHECK(h.At(150)->at[0] == doctest::Approx(1.0f));
    CHECK(h.At(150)->yaw == doctest::Approx(0.5f));
    CHECK(h.At(200)->at[0] == doctest::Approx(2.0f));
    CHECK(h.At(500)->at[0] == doctest::Approx(2.0f));  // newer than the record: the last pose
    CHECK_FALSE(h.At(50).has_value());                 // older than the record: not known
    // The ring keeps the newest four.
    for (std::uint64_t t = 300; t <= 600; t += 100) {
        h.Push(t, {{static_cast<float>(t) / 100.0f, 0, 0}, 0.0f});
    }
    CHECK_FALSE(h.At(200).has_value());
    CHECK(h.At(450)->at[0] == doctest::Approx(4.5f));
    h.Clear();
    CHECK_FALSE(h.At(450).has_value());
}

TEST_CASE("platform carry: a copy on our rising lift is drawn on it, not sunk into it") {
    CoopPlatformCarry::Store s;
    // Our lift rises 2 m/s (the walk every 2 frames: 66 ms).
    for (std::uint64_t t = 1000; t <= 1330; t += 66) {
        s.Feed({{0xa0, {0.0f, 2.0f * static_cast<float>(t - 1000) / 1000.0f, 0.0f}}}, t);
    }
    // At 1330 the lift is at y 0.66; the copy is shown 100 ms late: it stood on the lift at y ~0.46.
    const Vec3 shown{0.5f, 0.46f, 0.3f};
    const auto c = s.Carried(shown, 100, 1330);
    REQUIRE(c.has_value());
    CHECK((*c)[0] == doctest::Approx(0.5f));
    CHECK((*c)[1] == doctest::Approx(0.66f).epsilon(0.01));
    CHECK((*c)[2] == doctest::Approx(0.3f));
    // Off the lift's footprint (2 m to the side): not carried.
    CHECK_FALSE(s.Carried({2.5f, 0.46f, 0.0f}, 100, 1330).has_value());
    // High over it (3 m up) or well under it: not carried.
    CHECK_FALSE(s.Carried({0.0f, 3.5f, 0.0f}, 100, 1330).has_value());
    CHECK_FALSE(s.Carried({0.0f, -0.6f, 0.0f}, 100, 1330).has_value());
    // No delay, or a delay older than the lift's record: nothing.
    CHECK_FALSE(s.Carried(shown, 0, 1330).has_value());
    CHECK_FALSE(s.Carried(shown, 2000, 1330).has_value());
}

TEST_CASE("platform carry: the lift the copy stood on THEN decides, and a gone lift carries nothing") {
    CoopPlatformCarry::Store s;
    // A lift that came down fast: 100 ms ago at y 2, now at y 0. The copy stood on the floor at y 0 then
    // (2 m under the lift's then-place: below its footprint), so the lift now under it does not carry it.
    s.Feed({{0xb0, {0.0f, 2.0f, 0.0f}}}, 1000);
    s.Feed({{0xb0, {0.0f, 1.0f, 0.0f}}}, 1050);
    s.Feed({{0xb0, {0.0f, 0.0f, 0.0f}}}, 1100);
    CHECK_FALSE(s.Carried({0.0f, -0.6f, 0.0f}, 100, 1100).has_value());
    // A copy that stood on it then goes down with it.
    const auto c = s.Carried({0.0f, 2.0f, 0.0f}, 100, 1100);
    REQUIRE(c.has_value());
    CHECK((*c)[1] == doctest::Approx(0.0f));
    // A record that jumped (a reset: 10 m in one walk) is no lift's move: nothing carried.
    s.Feed({{0xb0, {0.0f, 10.0f, 0.0f}}}, 1150);
    CHECK_FALSE(s.Carried({0.0f, 0.5f, 0.0f}, 100, 1150).has_value());
    // The walk stopped seeing the lift (scene change): after kGoneMs it carries nothing.
    CHECK_FALSE(s.Carried({0.0f, 10.0f, 0.0f}, 100, 1150 + CoopPlatformCarry::kGoneMs + 1).has_value());
    s.Clear();
    CHECK_FALSE(s.Carried({0.0f, 10.0f, 0.0f}, 100, 1150).has_value());
}

namespace {
using CoopPlatformCarry::MotorLift;
using CoopPlatformCarry::Out;
using CoopPlatformCarry::Solids;
using CoopPlatformCarry::SolidOf;
constexpr float kPi = 3.14159265f;
const char* const kPillar = "Obj_DodongoCave_MoveFloor_A_01";
const char* const kFloat = "Obj_WaterTemple_FloatFloor_HookShot_A_02";

MotorLift Motor(const char* name, float y, float yaw = 0.0f) { return {0xd0, SolidOf(name), {10.5f, y, -23.0f}, yaw}; }
Capsule Child(float dx, float y, float dz) { return CoopPuppetBody::LinkBody({10.5f + dx, y, -23.0f + dz}, false); }
}  // namespace

TEST_CASE("motor lift: the table is the motor lifts' own shapes, closed outlines") {
    REQUIRE(SolidOf(kPillar) != nullptr);
    CHECK(SolidOf(kPillar)->travel == doctest::Approx(3.6f));
    CHECK(SolidOf("Obj_InsideJabu_Jabu_ElevatorLift_A_01") == nullptr);  // moved by place: no motor to hold back
    CHECK(SolidOf("Obj_ForestTemple_Elevator_A_01") == nullptr);
    for (const auto& s : CoopPlatformCarry::kSolids) {
        CAPTURE(s.name);
        CHECK(s.bottom < s.top);
        REQUIRE(s.points >= 3);
        REQUIRE(s.points <= s.outline.size());
        std::array<float, 2> way{};
        CHECK(CoopPlatformCarry::OutsideBy(s, 0.0f, 0.0f, way) < -1.0f);
        CHECK(CoopPlatformCarry::OutsideBy(s, 9.0f, 0.0f, way) > 5.0f);
        CHECK(way[0] > 0.9f);
    }
}

TEST_CASE("motor lift: their lift falls 0 to 3.6 m under ours, the body stays on ours all the way (0152)") {
    Solids s;
    std::uint64_t t = 1000;
    for (float gap = 0.0f; gap <= 3.6f; gap += 0.02f, t += 33) {
        CAPTURE(gap);
        s.Feed({Motor(kPillar, 96.5f + gap, kPi)}, t);  // ours rises 0.6 m/s, theirs stands still
        const auto out = s.KeepOut(Child(0.4f, 96.48f, 0.3f), t);
        const float top = 96.5f + gap - 0.02f;
        CHECK(out.place[1] >= top - CoopPlatformCarry::kSinkM);  // never inside
        CHECK(out.place[1] <= top + CoopPlatformCarry::kMaxLeadM);
        CHECK(out.place[0] == doctest::Approx(10.9f));
    }
}

TEST_CASE("motor lift: ours waits at the top while theirs still rises, then both stand: their own place again (0152)") {
    Solids s;
    s.Feed({Motor(kPillar, 100.1f)}, 1000);
    s.Feed({Motor(kPillar, 100.1f)}, 1066);
    for (float theirs = 97.0f; theirs < 100.0f; theirs += 0.1f) {
        const auto out = s.KeepOut(Child(0.0f, theirs, 0.0f), 1066);
        CHECK(out.how == Out::top);
        CHECK(out.place[1] == doctest::Approx(100.08f));
    }
    // Standing on it, or jumping over it: nothing is changed.
    CHECK(s.KeepOut(Child(0.0f, 100.06f, 0.0f), 1066).how == Out::no);
    CHECK(s.KeepOut(Child(0.0f, 101.5f, 0.0f), 1066).how == Out::no);
}

TEST_CASE("motor lift: a hop onto their low lift while ours is 1 to 3 m higher (0152)") {
    for (const float higher : {1.0f, 2.0f, 3.0f}) {
        CAPTURE(higher);
        Solids s;
        s.Feed({Motor(kPillar, 96.5f + higher)}, 1000);
        // Beside it: their place. At its wall: beside, only just. Over the edge: on top of ours.
        CHECK(s.KeepOut(Child(3.3f, 96.9f, 0.0f), 1000).how == Out::no);
        const auto wall = s.KeepOut(Child(2.9f, 96.9f, 0.0f), 1000);
        CHECK(wall.how == Out::aside);
        CHECK(wall.place[0] == doctest::Approx(10.5f + 2.87f + CoopPuppetBody::kChildRadius).epsilon(0.002));
        CHECK(wall.place[1] == 96.9f);
        CHECK(s.KeepOut(Child(2.5f, 96.6f, 0.0f), 1000).how == Out::top);  // past CoopLiftRide's 1.8 m footprint
    }
}

TEST_CASE("motor lift: the outline turns with the lift") {
    Solids s;
    s.Feed({Motor(kFloat, 50.0f, kPi)}, 1000);  // it reaches 2.27 m to its -z, 1.54 m to its +z: turned round here
    CHECK(s.KeepOut(Child(0.0f, 49.5f, 2.0f), 1000).how == Out::top);
    CHECK(s.KeepOut(Child(0.0f, 49.5f, -2.0f), 1000).how == Out::no);
    const auto out = s.KeepOut(Child(0.0f, 49.5f, 2.35f), 1000);
    CHECK(out.how == Out::aside);
    CHECK(out.place[2] > -23.0f + 2.45f);
}

TEST_CASE("motor lift: a player under a thin lift keeps their place, and one it came down on goes beside it") {
    Solids s;
    s.Feed({Motor(kFloat, 50.0f)}, 1000);  // 1.16 m thick: its underside is at 48.87
    CHECK(s.KeepOut(Child(0.0f, 47.0f, 0.0f), 1000).how == Out::no);
    CHECK(s.KeepOut(Child(0.0f, 48.87f - CoopPuppetBody::kChildHeight, 0.0f), 1000).how == Out::no);
    const auto low = s.KeepOut(Child(0.0f, 48.2f, 0.0f), 1000);
    CHECK(low.how == Out::aside);
    CHECK(s.KeepOut({low.place, CoopPuppetBody::kChildRadius, CoopPuppetBody::kChildHeight}, 1000).how == Out::no);
    // The Shadow Temple's pillar comes down from above and is 43 m tall: nobody is ever put on top of it.
    Solids shadow;
    shadow.Feed({Motor("Obj_ShadowTemple_MoveFloor_A_03", 50.0f)}, 1000);
    CHECK(shadow.KeepOut(Child(0.5f, 51.0f, 0.0f), 1000).how == Out::aside);
}

TEST_CASE("motor lift: a gone lift, a cleared store and solo change nothing") {
    Solids s;
    CHECK(s.KeepOut(Child(0.0f, 96.0f, 0.0f), 1000).how == Out::no);
    s.Feed({Motor(kPillar, 98.0f)}, 1000);
    CHECK(s.KeepOut(Child(0.0f, 96.5f, 0.0f), 1000).how == Out::top);
    CHECK(s.KeepOut(Child(0.0f, 96.5f, 0.0f), 1001 + CoopPlatformCarry::kGoneMs).how == Out::no);
    s.Clear();
    CHECK(s.KeepOut(Child(0.0f, 96.5f, 0.0f), 1000).how == Out::no);
}

TEST_CASE("motor lift: a stop mid-way is said once, a wait at either end never") {
    Solids s;
    std::size_t lines = 0;
    std::uint64_t t = 1000;
    const auto run = [&](float y, int frames) {
        for (int i = 0; i < frames; ++i, t += 66) lines += s.Feed({Motor(kPillar, y)}, t).size();
    };
    for (float y = 96.5f; y <= 100.1f; y += 0.04f) run(y, 1);
    run(100.1f, 100);  // the wait at the top
    CHECK(lines == 0);
    for (float y = 100.1f; y >= 98.3f; y -= 0.04f) run(y, 1);
    run(98.3f, 100);
    CHECK(lines == 1);
    run(98.2f, 1);
    CHECK(lines == 2);  // moves again
    // fix-audit-low-0152: a lift that rests between floors is said 8 times, not for ever.
    for (int i = 0; i < 20; ++i) {
        run(98.3f, 100);
        run(98.2f, 1);
    }
    CHECK(lines == 2 * CoopPlatformCarry::kSaidStops);
}

TEST_CASE("platform carry: the Shadow Temple ship carries whoever stands on its deck, a lift keeps its circle") {
    using CoopPlatformCarry::kShipFootprint;
    CoopPlatformCarry::Store s;
    // 3.5 m/s along -x; the copy is shown 200 ms late.
    for (std::uint64_t t = 1000; t <= 1330; t += 66) {
        const float x = 100.0f - 3.5f * static_cast<float>(t - 1000) / 1000.0f;
        s.Feed({{0xc0, {x, 39.26f, -62.2f}, 0.0f, kShipFootprint}}, t);
    }
    const auto c = s.Carried({80.0f, 46.0f, -60.0f}, 200, 1330);  // 20 m along the deck
    REQUIRE(c.has_value());
    CHECK((*c)[0] == doctest::Approx(80.0f - 0.7f).epsilon(0.001));
    CHECK((*c)[1] == doctest::Approx(46.0f));
    CHECK_FALSE(s.Carried({99.0f, 41.3f, -62.0f}, 200, 1330).has_value());  // the hull's side, under the deck
    CHECK_FALSE(s.Carried({99.0f, 46.0f, -45.0f}, 200, 1330).has_value());  // beside it
    CHECK_FALSE(s.Carried({130.0f, 46.0f, -62.0f}, 200, 1330).has_value());  // still on the dock
    // The same place over a lift is off it.
    CoopPlatformCarry::Store lift;
    lift.Feed({{0xa0, {100.0f, 39.26f, -62.2f}}}, 1000);
    lift.Feed({{0xa0, {99.3f, 39.26f, -62.2f}}}, 1200);
    CHECK_FALSE(lift.Carried({80.0f, 46.0f, -60.0f}, 200, 1200).has_value());
    // Its box turns with it, as Carry turns the rider: a quarter turn puts the bow's far end along z.
    const CoopPuppetBody::Pose at{{0.0f, 0.0f, 0.0f}, 0.0f};
    const CoopPuppetBody::Pose turned{{0.0f, 0.0f, 0.0f}, 1.5707963f};
    const Vec3 bow{-23.0f, 7.0f, 0.0f};
    CHECK(CoopPlatformCarry::Stands(bow, at, kShipFootprint));
    CHECK_FALSE(CoopPlatformCarry::Stands(bow, turned, kShipFootprint));
    CHECK(CoopPlatformCarry::Stands(CoopPuppetBody::Carry(at, turned, bow), turned, kShipFootprint));
}

TEST_CASE("platform carry: the footprint is CoopLiftRide's rider footprint") {
    CHECK(CoopPlatformCarry::kRadiusM == 1.8f);
    CHECK(CoopPlatformCarry::kBelowM == 0.5f);
    CHECK(CoopPlatformCarry::kAboveM == 2.5f);
}
