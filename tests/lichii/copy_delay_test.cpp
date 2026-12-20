// SPDX-License-Identifier: GPL-3.0-or-later
// build-sync-enemies-0144 P3: the enemy copies' adaptive delay (lichii/hook/coop_copy_delay.h).
#include <doctest/doctest.h>

#include "coop_copy_delay.h"

using namespace CoopCopyDelay;

namespace {

constexpr std::uint64_t kDrawUs = 16'000;

// Owner 2's first draw: its window opens.
std::uint64_t Open(Table& t, std::uint64_t at = 1'000'000) {
    t.Show(2, false, at);
    return at;
}

// One whole window of owner 2's moving copy draws, one per kDrawUs after `at` (the last draw closes it); every
// `every`-th one starved (0: none). The time of the closing draw.
std::uint64_t Window(Table& t, std::uint64_t at, int every) {
    for (std::uint64_t i = 1; i * kDrawUs <= kWindowUs; ++i) {
        t.Show(2, every != 0 && i % every == 0, at + i * kDrawUs);
    }
    return at + kWindowUs;
}

} // namespace

TEST_CASE("copy delay: copies drawn past their newest sample too often raise their owner's delay, step by step, capped") {
    Table t;
    t.Reset();
    Table::SetOn(true);
    CHECK(Table::ExtraUs(2) == 0);
    std::uint64_t at = Window(t, Open(t), 4);  // 25% starved
    CHECK(Table::ExtraUs(2) == kRaiseUs);
    CHECK(Table::ExtraUs(3) == 0);  // per owner
    for (int i = 0; i < 20; ++i) at = Window(t, at, 4);
    CHECK(Table::ExtraUs(2) == kMaxExtraUs);
    const auto s = t.TakeStats();
    REQUIRE(s.size() == 1);
    CHECK(s[0].owner == 2);
    CHECK(s[0].raises == (kMaxExtraUs + kRaiseUs - 1) / kRaiseUs);
    CHECK(s[0].starved > 0);
    t.Reset();
    Table::SetOn(false);
}

TEST_CASE("copy delay: a clean line lowers it slowly, a little starving holds it, too few draws decide nothing") {
    Table t;
    t.Reset();
    Table::SetOn(true);
    std::uint64_t at = Window(t, Open(t), 4);
    at = Window(t, at, 4);
    REQUIRE(Table::ExtraUs(2) == 2 * kRaiseUs);
    at = Window(t, at, 0);  // none starved
    CHECK(Table::ExtraUs(2) == 2 * kRaiseUs - kLowerUs);
    at = Window(t, at, 50);  // 2%: between the two shares, held
    CHECK(Table::ExtraUs(2) == 2 * kRaiseUs - kLowerUs);
    // A window with fewer than kMinShows draws (one copy seen now and then): nothing changes.
    for (int i = 1; i <= 10; ++i) t.Show(2, true, at + i * 300'000);
    at += 10 * 300'000;
    CHECK(Table::ExtraUs(2) == 2 * kRaiseUs - kLowerUs);
    for (int i = 0; i < 20; ++i) at = Window(t, at, 0);
    CHECK(Table::ExtraUs(2) == 0);
    t.Reset();
    Table::SetOn(false);
}

TEST_CASE("copy delay: samples' lateness and spacing for the log, long gaps (a still enemy) are not spacing") {
    Table t;
    t.Reset();
    t.Sample(4, 1'000'000, 1'030'000, 0);
    t.Sample(4, 1'050'000, 1'120'000, 1'000'000);
    t.Sample(4, 2'050'000, 2'060'000, 1'050'000);  // 1 s after: a still enemy's
    t.Sample(0, 1'000'000, 1'500'000, 0);          // nobody's: not counted
    const auto s = t.TakeStats();
    REQUIRE(s.size() == 1);
    CHECK(s[0].owner == 4);
    CHECK(s[0].samples == 3);
    CHECK(s[0].late_max_us == 70'000);
    CHECK(s[0].late_avg_us == (30'000 + 70'000 + 10'000) / 3);
    CHECK(s[0].spacing_avg_us == 50'000);
    CHECK(s[0].spacing_max_us == 50'000);
    CHECK(t.TakeStats().empty());  // taken
    t.Reset();
}

TEST_CASE("copy delay: off (LICHII_COOP_COPY_DELAY=0, and by default) counts but never raises") {
    Table t;
    t.Reset();
    Table::SetOn(false);
    std::uint64_t at = Open(t);
    for (int i = 0; i < 5; ++i) at = Window(t, at, 2);
    CHECK(Table::ExtraUs(2) == 0);
    const auto s = t.TakeStats();
    REQUIRE(s.size() == 1);
    CHECK(s[0].raises == 0);
    CHECK(s[0].starved > 0);
    t.Reset();
}
