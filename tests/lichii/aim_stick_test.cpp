// design-n64-aim-stick-0152 phase 1: "Aim with the left stick" (coop_aim_stick.h).
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <limits>

#include "coop_aim_stick.h"

using CoopAimStick::Mode;

TEST_CASE("aim stick: only RangedAttack 121 and HookshotShoot 5 are aim verbs") {
    CHECK(CoopAimStick::IsAimVerb(121));
    CHECK(CoopAimStick::IsAimVerb(5));
    for (const int v : {0, 1, 4, 6, 120, 122, 235, 238, -1}) CHECK_FALSE(CoopAimStick::IsAimVerb(v));
    CHECK(CoopAimStick::Applies(Mode::kOn, 121));
    CHECK(CoopAimStick::Applies(Mode::kInverted, 5));
    CHECK_FALSE(CoopAimStick::Applies(Mode::kOff, 121));
    CHECK_FALSE(CoopAimStick::Applies(Mode::kOn, 235));
}

TEST_CASE("aim stick: on, the move stick aims and Link stands, inverted flips Y, off leaves every bit") {
    std::array<float, 4> s{0.5f, -0.75f, 0.0f, 0.0f};
    CoopAimStick::Swap(s, Mode::kOn);
    CHECK((s == std::array<float, 4>{0.0f, 0.0f, 0.5f, -0.75f}));
    s = {0.5f, -0.75f, 0.0f, 0.0f};
    CoopAimStick::Swap(s, Mode::kInverted);
    CHECK((s == std::array<float, 4>{0.0f, 0.0f, 0.5f, 0.75f}));
    // The aim stick pushed further on an axis keeps that axis (a pad with two sticks aims with either).
    s = {0.25f, 0.5f, -0.9f, 0.1f};
    CoopAimStick::Swap(s, Mode::kOn);
    CHECK((s == std::array<float, 4>{0.0f, 0.0f, -0.9f, 0.5f}));
    // Off: bit-identical, also a NaN and a negative zero.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::array<float, 4> before{nan, -0.0f, 0.3f, -1.0f};
    s = before;
    CoopAimStick::Swap(s, Mode::kOff);
    CHECK(std::memcmp(s.data(), before.data(), sizeof before) == 0);
    // On with a non-finite move value: treated as 0 (never written into the aim stick).
    s = {nan, 0.0f, 0.2f, 0.0f};
    CoopAimStick::Swap(s, Mode::kOn);
    CHECK((s == std::array<float, 4>{0.0f, 0.0f, 0.2f, 0.0f}));
}

TEST_CASE("aim stick: the ini key, seat order, no line when every seat is off") {
    CoopAimStick::Modes m{};
    CHECK(CoopAimStick::ToKey(m).empty());
    m[0] = Mode::kOn;
    CHECK(CoopAimStick::ToKey(m) == "on,off,off,off");
    m[2] = Mode::kInverted;
    CHECK(CoopAimStick::ToKey(m) == "on,off,inverted,off");
    CHECK(CoopAimStick::FromKey("on,off,inverted,off") == m);
    CHECK(CoopAimStick::FromKey(CoopAimStick::ToKey(m)) == m);
    CHECK(CoopAimStick::FromKey("") == CoopAimStick::Modes{});
    CHECK(CoopAimStick::FromKey(" Inverted ")[0] == Mode::kInverted);
    CHECK(CoopAimStick::FromKey("1")[0] == Mode::kOn);
    CHECK(CoopAimStick::FromKey("off,on")[1] == Mode::kOn);
    CHECK(CoopAimStick::FromKey("bogus,on,x,y,z,on")[0] == Mode::kOff);
    CHECK(CoopAimStick::FromKey("bogus,on,x,y,z,on")[1] == Mode::kOn);
}

TEST_CASE("aim stick: Seats keeps each seat's mode") {
    CoopAimStick::Seats::SetAll(CoopAimStick::FromKey("inverted,on"));
    CHECK(CoopAimStick::Seats::Of(0) == Mode::kInverted);
    CHECK(CoopAimStick::Seats::Of(1) == Mode::kOn);
    CHECK(CoopAimStick::Seats::Of(2) == Mode::kOff);
    CHECK(CoopAimStick::Seats::Of(4) == Mode::kOff);
    CHECK(CoopAimStick::Seats::AnyExtra());
    CoopAimStick::Seats::SetAll(CoopAimStick::FromKey("on"));
    CHECK_FALSE(CoopAimStick::Seats::AnyExtra());   // (the first Link's alone)
    CoopAimStick::Seats::SetAll(CoopAimStick::FromKey("off,off,off,inverted"));
    CHECK(CoopAimStick::Seats::AnyExtra());
    CoopAimStick::Seats::SetAll({});
    CHECK(CoopAimStick::Seats::Of(0) == Mode::kOff);
    CHECK_FALSE(CoopAimStick::Seats::AnyExtra());
}
