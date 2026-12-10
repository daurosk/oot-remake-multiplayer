// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <limits>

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

TEST_CASE("heroes villains: the held enemy is kept above the form, out of its attacks' reach") {
    const hv::Place form{-17.3f, 100.0f, 3.9f};
    const hv::Place held = hv::HeldPlace(form);
    CHECK(held[0] == form[0]);
    CHECK(held[2] == form[2]);
    CHECK(held[1] - form[1] >= 8.0f);  // (a Moblin's charge and club reach a few metres at most)
    CHECK(hv::NeedsCarry(form, held));  // (one standing on the form's place is moved up)
    CHECK_FALSE(hv::NeedsCarry(held, hv::HeldPlace(form)));
}

TEST_CASE("heroes villains: only a change of place ends a possession") {
    CHECK_FALSE(hv::PlaceEnds(false, false, false, false));
    CHECK(hv::PlaceEnds(true, false, false, false));
    CHECK(hv::PlaceEnds(false, true, false, false));
    CHECK(hv::PlaceEnds(false, false, true, true));
    CHECK_FALSE(hv::PlaceEnds(false, false, false, true));  // (the overworld's areas are not rooms)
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
