// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cmath>

#include "coop_bongo_hands.h"

using namespace CoopBongoHands;

namespace {
constexpr Point kCentre{-138.3f, -11.5f, 22.0f};  // the drum's middle
Point At(float x, float z) { return {kCentre[0] + x, kCentre[1], kCentre[2] + z}; }
Hands::Seen Hand(std::uint64_t a, bool ours = true, bool no_hit = false) { return {a, At(0, 0), false, ours, no_hit}; }
float Flat(const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[2] - b[2]); }
}  // namespace

TEST_CASE("Bongo's small hands: the table, and none solo or with the option off") {
    CHECK(For(false, 8) == Rules{});
    CHECK(For(true, 1) == Rules{});
    CHECK(For(true, 2) == Rules{1, 1});
    CHECK(For(true, 3) == Rules{2, 2});
    CHECK(For(true, 4) == Rules{2, 3});
    CHECK(For(true, 8) == Rules{4, 5});
    CHECK(For(true, 16) == Rules{8, 8});
    CHECK(For(true, 99) == For(true, 16));
    Hands h;
    CHECK(h.Plan({}, true, false, {}, {At(0, 0)}, kCentre, 1'000'000) == 0);
}

TEST_CASE("Bongo's small hands: a wave comes at different players, clear of all of them, up to the limit") {
    Hands h;
    const Rules four = For(true, 4);
    const std::vector<Point> players{At(-9, 0), At(9, 0), At(0, 9), At(0, -9)};
    CHECK(h.Plan(four, true, false, {}, players, kCentre, 1000) == 0);
    CHECK(h.Plan(four, true, false, {}, players, kCentre, 20'999) == 0);
    REQUIRE(h.Plan(four, true, false, {}, players, kCentre, 21'000) == 2);
    CHECK(h.Waiting());
    std::vector<std::size_t> near;
    for (const auto& m : h.All()) {
        std::size_t best = 0;
        for (std::size_t i = 0; i < players.size(); ++i) {
            CHECK(Flat(m.at, players[i]) >= Hands::kClearM);
            if (Flat(m.at, players[i]) < Flat(m.at, players[best])) best = i;
        }
        near.push_back(best);
        CHECK(Flat(m.at, kCentre) <= Hands::kDrumM);
    }
    CHECK(near[0] != near[1]);
    CHECK(h.Bind({{1, 0x100}, {2, 0x200}}) == std::vector<std::uint64_t>{0x100, 0x200});
    CHECK(h.Bind({{1, 0x100}, {2, 0x200}}).empty());
    CHECK_FALSE(h.Waiting());
    const std::vector<Hands::Seen> two{Hand(0x100), Hand(0x200)};
    CHECK(h.Plan(four, true, false, two, players, kCentre, 22'000) == 0);
    CHECK(h.Plan(four, true, false, two, players, kCentre, 51'999) == 0);
    CHECK(h.Plan(four, true, false, two, players, kCentre, 52'000) == 1);  // three alive at most
}

TEST_CASE("Bongo's small hands: none while his eye is open, nor just after") {
    Hands h;
    const Rules two = For(true, 2);
    const std::vector<Point> players{At(-5, 0), At(5, 0)};
    h.Plan(two, true, false, {}, players, kCentre, 0);
    CHECK(h.Plan(two, true, true, {}, players, kCentre, 25'000) == 0);
    CHECK(h.Plan(two, true, false, {}, players, kCentre, 29'999) == 0);
    CHECK(h.Plan(two, true, false, {}, players, kCentre, 30'000) == 1);
}

TEST_CASE("Bongo's small hands: a hand-over or a joiner makes no wave twice") {
    Hands other;  // a game that did not run him
    const Rules two = For(true, 2);
    const std::vector<Point> players{At(-5, 0), At(5, 0)};
    other.Plan(two, false, false, {}, players, kCentre, 0);
    CHECK(other.Plan(two, false, false, {}, players, kCentre, 20'000) == 0);
    CHECK(other.Plan(two, false, false, {Hand(0x100, false)}, players, kCentre, 20'500) == 0);
    CHECK(other.Plan(two, true, false, {}, players, kCentre, 21'000) == 0);  // his game now, the hand just killed
    CHECK(other.Plan(two, true, false, {}, players, kCentre, 50'500) == 1);
    Hands joiner;
    CHECK(joiner.Plan(two, true, false, {Hand(0x100)}, players, kCentre, 40'000) == 0);
}

TEST_CASE("Bongo's small hands: the count is of now, and a wave due with one player standing is let pass") {
    Hands h;
    const std::vector<Point> four{At(-9, 0), At(9, 0), At(0, 9), At(0, -9)};
    const std::vector<Point> one{At(-9, 0)};
    h.Plan(For(true, 4), true, false, {}, four, kCentre, 0);
    CHECK(h.Plan(For(true, 1), true, false, {}, one, kCentre, 20'000) == 0);
    CHECK(h.Plan(For(true, 4), true, false, {}, four, kCentre, 20'100) == 0);  // got up: not all at once
    CHECK(h.Plan(For(true, 4), true, false, {}, four, kCentre, 50'000) == 2);
}

TEST_CASE("Bongo's small hands: one not made is given up, one gone is forgotten") {
    Hands h;
    const Rules two = For(true, 2);
    const std::vector<Point> players{At(-5, 0), At(5, 0)};
    h.Plan(two, true, false, {}, players, kCentre, 0);
    REQUIRE(h.Plan(two, true, false, {}, players, kCentre, 20'000) == 1);
    h.Plan(two, true, false, {}, players, kCentre, 24'001);
    CHECK_FALSE(h.Waiting());
    h.Keep({});
    CHECK(h.All().empty());
}

TEST_CASE("Bongo's small hands: a hold ends by itself, and all of ours go when he dies") {
    Hands h;
    CHECK(h.LetGo({Hand(1, true, true), Hand(2), Hand(3, false, true)}, false, 1000).empty());
    CHECK(h.LetGo({Hand(1, true, true), Hand(2), Hand(3, false, true)}, false, 4'999).empty());
    CHECK(h.LetGo({Hand(1, true, true), Hand(2), Hand(3, false, true)}, false, 5'000) == std::vector<std::uint64_t>{1});
    CHECK(h.LetGo({Hand(1, true, true)}, false, 5'100).empty());
    CHECK_FALSE(h.ToldAgain(1));
    CHECK(h.LetGo({Hand(1, true, true)}, false, 7'000) == std::vector<std::uint64_t>{1});
    CHECK(h.ToldAgain(1));  // (its life is taken off now, not by a hit)
    CHECK(h.LetGo({Hand(1), Hand(2), Hand(3, false)}, false, 7'100).empty());
    CHECK(h.LetGo({Hand(2), Hand(3, false)}, true, 7'200) == std::vector<std::uint64_t>{2});
}

TEST_CASE("Bongo's small hands: each starts on the drum's skin, whoever is at its edge, off it or in the air") {
    // Lane, 2026-12-22: a player stands safely 9.4 m from the drum's middle and is off the edge at 10.9 m.
    std::vector<Point> ring;
    for (int i = 0; i < 16; ++i) {
        const float turn = 6.2831853f * static_cast<float>(i) / 16.0f;
        ring.push_back(At(9.4f * std::cos(turn), 9.4f * std::sin(turn)));
    }
    Point up = At(0, -9.4f);
    up[1] += 6.0f;  // thrown up by the drum
    for (const auto& players : {std::vector<Point>{At(18, 0), At(-18, 0)}, std::vector<Point>{up, At(0, -9.0f)}, ring}) {
        Hands h;
        const Rules rules = For(true, static_cast<unsigned>(players.size()));
        h.Plan(rules, true, false, {}, players, kCentre, 0);
        REQUIRE(h.Plan(rules, true, false, {}, players, kCentre, 20'000) == rules.wave);
        for (const auto& m : h.All()) {
            CHECK(Flat(m.at, kCentre) <= Hands::kDrumM);
            CHECK(m.at[1] == kCentre[1]);
        }
    }
    CHECK(Near(At(0, -9.4f), kCentre));  // the drum's far side is his room too
    CHECK_FALSE(Near(At(0, 60), kCentre));
}
