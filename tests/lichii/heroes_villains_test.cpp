// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <limits>
#include <vector>

#include "coop_heroes_villains.h"

namespace hv = CoopHeroesVillains;

TEST_CASE("heroes villains: touch reach is the kind's radius plus half a metre, height within 2 m") {
    const hv::Place enemy{10.0f, 0.0f, 10.0f};
    CHECK(hv::Touching({12.7f, 0.0f, 10.0f}, enemy, 2.3f));    // 2.7 m flat: in (2.3 + 0.5)
    CHECK_FALSE(hv::Touching({12.9f, 0.0f, 10.0f}, enemy, 2.3f));
    CHECK(hv::Touching({10.0f, 1.9f, 10.4f}, enemy, 0.0f));    // no radius: 0.5 m
    CHECK_FALSE(hv::Touching({10.0f, 2.1f, 10.0f}, enemy, 2.3f));  // too high
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(hv::Touching({nan, 0.0f, 10.0f}, enemy, 2.3f));
}

TEST_CASE("heroes villains: the hidden enemy is carried with the form") {
    CHECK_FALSE(hv::NeedsCarry({0, 0, 0}, {0.2f, 0, 0}));
    CHECK(hv::NeedsCarry({0, 0, 0}, {0, 0, 0.3f}));
    CHECK(hv::NeedsCarry({0, 0, 0}, {300.0f, 0, 400.0f}));  // (any distance: there is no leash)
    CHECK_FALSE(hv::NeedsCarry({0, 0, 0}, {std::numeric_limits<float>::infinity(), 0, 0}));
}

TEST_CASE("heroes villains: only a change of place ends a possession") {
    CHECK_FALSE(hv::PlaceEnds(false, false, false, false));
    CHECK(hv::PlaceEnds(true, false, false, false));
    CHECK(hv::PlaceEnds(false, true, false, false));
    CHECK(hv::PlaceEnds(false, false, true, true));
    CHECK_FALSE(hv::PlaceEnds(false, false, false, true));  // (the overworld's areas are not rooms)
}

TEST_CASE("heroes villains: the enemy a form gave back is not taken again until the spirit leaves it") {
    // fix-spirit-flight (lane NEXT2-126): released under the spirit, the quiet time over, the touch held on.
    hv::TouchHold t;
    t.Spare(7u);
    t.Reset();  // (the quiet time after the end resets every step)
    CHECK_FALSE(t.Step(7u, 1000));
    CHECK_FALSE(t.Step(7u, 5000));
    CHECK_FALSE(t.Step(7u, 9000));
    CHECK(t.Step(8u, 9100) == std::nullopt);  // another enemy: its own hold
    CHECK(t.Step(8u, 9300) == 8u);
    t.Spare(7u);
    CHECK_FALSE(t.Step(std::nullopt, 9400));  // left once
    CHECK_FALSE(t.Step(7u, 9500));
    CHECK(t.Step(7u, 9700) == 7u);            // touched again: a take as any other
}

TEST_CASE("heroes villains: another touched enemy goes before the one a form gave back") {
    // fix-pr-433-on-top: two enemies under the spirit after a leave; the spared one is listed first.
    struct E {
        std::uint64_t actor;
        bool touched;
    };
    const auto touched = [](const E& e) { return e.touched; };
    const auto key = [](const E& e) { return e.actor; };
    const std::vector<E> both{{7u, true}, {8u, true}};
    bool spared_touched = false;
    CHECK(hv::PickTouched(both, 7u, touched, key, &spared_touched)->actor == 8u);
    CHECK(spared_touched);
    CHECK(hv::PickTouched(both, 0u, touched, key)->actor == 7u);
    const std::vector<E> only{{7u, true}, {8u, false}};
    CHECK(hv::PickTouched(only, 7u, touched, key)->actor == 7u);  // (still seen: its spare stays)
    const std::vector<E> none{{7u, false}};
    CHECK(hv::PickTouched(none, 7u, touched, key) == nullptr);
    hv::TouchHold t;
    t.Spare(7u);
    CHECK(t.Spared() == 7u);
    CHECK_FALSE(t.Step(8u, 1000, true));
    CHECK(t.Step(8u, 1200, true) == 8u);  // the other enemy is taken while the spirit still sits on the spared one
    CHECK(t.Spared() == 7u);              // (and the spare stays: 7 alone is not taken)
    t.Reset();
    CHECK_FALSE(t.Step(7u, 1300));
    CHECK_FALSE(t.Step(7u, 9000));
    CHECK_FALSE(t.Step(8u, 9100));        // 7 no longer touched: the spare is over
    CHECK(t.Spared() == 0u);
}

TEST_CASE("heroes villains: the touch fires once after 0.2 s on the same enemy") {
    hv::TouchHold t;
    CHECK_FALSE(t.Step(7u, 1000));
    CHECK_FALSE(t.Step(7u, 1199));
    CHECK(t.Step(7u, 1200) == 7u);
    CHECK_FALSE(t.Step(7u, 1500));      // held on: not again
    CHECK_FALSE(t.Step(9u, 1600));      // another enemy starts again
    CHECK_FALSE(t.Step(std::nullopt, 1700));
    CHECK_FALSE(t.Step(9u, 1800));
    CHECK(t.Step(9u, 2000) == 9u);
}
