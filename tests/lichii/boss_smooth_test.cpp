// design-boss-copies-0152 P0: the numbers of the 10 s "boss copy anim" line (lichii/hook/coop_boss_smooth.h).

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>

#include "coop_boss_smooth.h"

using CoopBossSmooth::Counts;
using CoopBossSmooth::Lead;
using CoopBossSmooth::Mat3;
using CoopBossSmooth::Steps;

namespace {

Mat3 Yaw(float degrees) {
    const float r = degrees / 57.29578f;
    return {std::cos(r), 0.0f, std::sin(r), 0.0f, 1.0f, 0.0f, -std::sin(r), 0.0f, std::cos(r)};
}

// A copy put for `frames` game frames of 33 ms: its place along x and its yaw at each.
Counts Run(int frames, const std::function<float(int)>& x, const std::function<float(int)>& yaw) {
    Steps s;
    for (int i = 0; i < frames; ++i) {
        s.Put({x(i), 0.0f, 0.0f}, Yaw(yaw(i)), 1000.0 + i * 33.0);
    }
    return s.Take();
}

float Still(int) { return 0.0f; }

} // namespace

TEST_CASE("boss smooth: a resting boss counts no choppy draw (boss-copies P0)") {
    const Counts c = Run(300, Still, Still);
    CHECK(c.Choppy() == 0);
    CHECK(c.ChoppyPercent() == 0);
    CHECK(c.moving == 0);
    CHECK(c.resting > 280);
}

TEST_CASE("boss smooth: an even move, its start and stop, a ramp and a turn back are not choppy") {
    const auto walk = [](int i) { return 0.1f * static_cast<float>(std::clamp(i - 30, 0, 60)); };
    const Counts even = Run(150, walk, [](int i) { return 4.0f * static_cast<float>(std::clamp(i - 30, 0, 60)); });
    CHECK(even.Choppy() == 0);
    CHECK(even.moving >= 60);
    CHECK(even.moving <= 61);
    // Speeds up over 10 frames, runs, slows down.
    float at = 0.0f;
    const Counts ramp = Run(150, [&at](int i) {
        at += 0.02f * static_cast<float>(std::clamp(std::min(i - 20, 90 - i), 0, 10));
        return at;
    }, Still);
    CHECK(ramp.Choppy() == 0);
    // Sways to and fro: it stands at each end by itself.
    const Counts sway = Run(300, Still, [](int i) { return 30.0f * std::sin(static_cast<float>(i) * 0.1f); });
    CHECK(sway.Choppy() == 0);
}

TEST_CASE("boss smooth: jump, stop, go at the start of a turn is choppy (B1)") {
    // As start_hitch.py: the first step after a rest is 2.4x the even one, then it nearly stands for 3 frames.
    const Counts c = Run(120, Still, [](int i) {
        if (i < 30) return 0.0f;
        if (i < 34) return 9.6f;
        return 9.6f + 4.0f * static_cast<float>(i - 33);
    });
    CHECK(c.jumps == 1);
    CHECK(c.stands == 3);
    CHECK(c.worst == doctest::Approx(2.4f).epsilon(0.02));
    CHECK(c.ChoppyPercent() >= 4);
}

TEST_CASE("boss smooth: a single hop in a walk is choppy, a teleport and a gap are not") {
    const auto hop = [](int i) { return 0.1f * static_cast<float>(i) + (i >= 50 ? 0.5f : 0.0f); };
    CHECK(Run(100, hop, Still).jumps == 1);
    const auto teleport = [](int i) { return 0.1f * static_cast<float>(i) + (i >= 50 ? 20.0f : 0.0f); };
    CHECK(Run(100, teleport, Still).Choppy() == 0);
    Steps s;
    for (int i = 0; i < 40; ++i) {
        s.Put({0.1f * static_cast<float>(i), 0.0f, 0.0f}, std::nullopt, i * 33.0 + (i >= 20 ? 2000.0 : 0.0));
    }
    CHECK(s.Take().Choppy() == 0);
}

TEST_CASE("boss smooth: the lead keeps its sign and its furthest value, late starts are counted") {
    Lead l;
    CHECK(l.AvgMs() == 0);
    l.Play(80'000, 20.0f);
    l.Play(-20'000, 400.0f);
    CHECK(l.AvgMs() == 30);
    CHECK(l.max_us == 80'000);
    CHECK(l.waited == 1);
}
