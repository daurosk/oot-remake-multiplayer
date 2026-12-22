// design-sync-smoothness-0152 P0: the "coop: smooth:" counters (lichii/hook/coop_smooth_stats.h).

#include <doctest/doctest.h>

#include <string>

#include "coop_smooth_stats.h"

using CoopSmoothStats::Counts;
using CoopSmoothStats::Stats;

TEST_CASE("smooth stats: a copy moving at its speed is no jump, a hop past speed x time is, a carried one never") {
    Stats s;
    const coop::protocol::Vec3 v{3.0f, 0.0f, 0.0f};  // 3 m/s: 0.05 m a 16.667 ms frame
    s.Draw(1, {0.0f, 0.0f, 0.0f}, v, false, false, false, 1'000'000);
    s.Draw(1, {0.05f, 0.0f, 0.0f}, v, false, false, false, 1'016'667);
    s.Draw(1, {0.10f, 0.0f, 0.0f}, v, true, true, false, 1'033'333);  // run on, starved
    Counts c = s.Take();
    CHECK(c.draws == 3);
    CHECK(c.run_on == 1);
    CHECK(c.starved == 1);
    CHECK(c.jumps == 0);
    s.Draw(1, {0.60f, 0.0f, 0.0f}, v, false, false, false, 1'050'000);  // 0.5 m in a frame: a hop
    s.Draw(1, {0.60f, 0.0f, 2.0f}, std::nullopt, false, false, true, 1'066'667);  // carried: not judged
    s.Draw(1, {9.0f, 0.0f, 9.0f}, std::nullopt, false, false, false, 2'000'000);  // a second away: not judged
    c = s.Take();
    CHECK(c.jumps == 1);
    CHECK(c.jump_max_m == doctest::Approx(0.5f).epsilon(0.01));
}

TEST_CASE("smooth stats: first samples over 10 s are counted apart, the line reads every counter") {
    Stats s;
    s.FirstSample(120'000);
    s.FirstSample(380'000);
    s.FirstSample(CoopSmoothStats::kFirstMaxUs + 1);
    s.PlatformWrite(0.12f, false);
    s.PlatformWrite(0.4f, false);
    s.PlatformWrite(0.2f, true);
    s.Blend(1.5f);
    s.Draw(7, {0.0f, 0.0f, 0.0f}, std::nullopt, true, false, false, 5);
    coop::net::ClockMoves clock;
    clock.moves = 3;
    clock.max_move_us = 41'000;
    clock.held_us = 52'000;
    const std::string line = CoopSmoothStats::Line(s.Take(), clock, 30'000);
    CHECK(line ==
          "30 s: clock moved 3 (max 41 ms, held 52 ms); copies draws 1: run-on 100.0 %, starved 0.0 %, blends 1 "
          "(max 1.50 m), jumps 0 (max 0.00 m); first sample after seen 2 avg 250 max 380 ms (over 10 s 1); "
          "platforms writes 2, glided 1 frames (max drift 0.400 s)");
    CHECK(s.Take().draws == 0);
}
