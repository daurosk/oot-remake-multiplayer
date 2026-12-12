// SPDX-License-Identifier: GPL-3.0-or-later
// Row 283: co-op's own share of a slow frame (hookshot/src/coop_frame_cost.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <string>

#include "coop_frame_cost.h"

using CoopFrameCost::kSlowUs;
using CoopFrameCost::kWindowUs;
using CoopFrameCost::Tally;

TEST_CASE("frame cost: a window of quick frames says nothing") {
    Tally t;
    std::uint64_t now = 1'000'000;
    for (int i = 0; i < 400; ++i, now += 16'667) {
        CHECK_FALSE(t.Note(1, 2'000, now).has_value());
    }
}

TEST_CASE("frame cost: slow calls are counted and said once, when their window ends") {
    Tally t;
    std::uint64_t now = 1'000'000;
    CHECK_FALSE(t.Note(1, 1'000, now).has_value());          // the window starts
    CHECK_FALSE(t.Note(1, kSlowUs + 5'000, now + 100'000).has_value());
    CHECK_FALSE(t.Note(2, 62'000, now + 200'000).has_value());
    CHECK_FALSE(t.Note(1, kSlowUs - 1, now + 300'000).has_value());  // (under the bar: not slow)
    const auto line = t.Note(1, 1'000, now + kWindowUs);
    REQUIRE(line.has_value());
    CHECK(line->find("2 of 5 calls") != std::string::npos);
    CHECK(line->find("the slowest 62.0 ms, site 2") != std::string::npos);
    // The next window starts clean: quick frames only, nothing said.
    CHECK_FALSE(t.Note(1, 1'000, now + kWindowUs + 1'000).has_value());
    CHECK_FALSE(t.Note(1, 1'000, now + 2 * kWindowUs + 1'000).has_value());
}

TEST_CASE("frame cost: the window's slowest call says its longest part (fix-283)") {
    Tally t;
    std::uint64_t now = 1'000'000;
    CHECK_FALSE(t.Note(2, 1'000, now, "reading", 500).has_value());
    CHECK_FALSE(t.Note(2, 40'000, now + 100'000, "hud", 30'000).has_value());
    CHECK_FALSE(t.Note(2, 90'000, now + 200'000, "objects-collect-walk", 85'000).has_value());
    CHECK_FALSE(t.Note(2, 30'000, now + 300'000, "puppets", 29'000).has_value());  // slow, not the slowest
    const auto line = t.Note(2, 1'000, now + kWindowUs, "rest", 100);
    REQUIRE(line.has_value());
    CHECK(line->find("the slowest 90.0 ms, site 2, part objects-collect-walk 85.0 ms)") != std::string::npos);
    // The next window starts clean: a slow call without a part says no part.
    CHECK_FALSE(t.Note(2, 50'000, now + kWindowUs + 10).has_value());
    const auto next = t.Note(2, 1'000, now + 2 * kWindowUs + 10);
    REQUIRE(next.has_value());
    CHECK(next->find("the slowest 50.0 ms, site 2)") != std::string::npos);
}
