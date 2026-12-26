// design-sync-smoothness-0152 P3: coop/presence/blend.hpp (how a copy is drawn between, past and across jumps of
// its owner's samples).
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>

#include "coop/presence/blend.hpp"

namespace bl = coop::presence::blend;

TEST_CASE("blend: the curve passes both samples with both velocities") {
    const bl::V3 a{0.0f, 0.0f, 0.0f}, b{1.0f, 0.5f, 0.0f};
    const bl::V3 va{20.0f, 5.0f, 0.0f}, vb{20.0f, 15.0f, 0.0f};
    const bl::Point p0 = bl::Hermite(a, b, va, vb, 0.0f, 50'000);
    const bl::Point p1 = bl::Hermite(a, b, va, vb, 1.0f, 50'000);
    for (int k = 0; k < 3; ++k) {
        CHECK(p0.position[k] == doctest::Approx(a[k]));
        CHECK(p1.position[k] == doctest::Approx(b[k]));
        CHECK(p0.velocity[k] == doctest::Approx(va[k]));
        CHECK(p1.velocity[k] == doctest::Approx(vb[k]));
    }
    // A curve, not a line: at the middle it leans toward the faster end's velocity on y.
    const bl::Point mid = bl::Hermite(a, b, va, vb, 0.5f, 50'000);
    CHECK(mid.position[0] == doctest::Approx(0.5f));
    CHECK(mid.position[1] < 0.25f);
}

TEST_CASE("blend: the guard joins a pair by a straight line when the curve would bulge or the gap is long") {
    const bl::V3 a{0.0f, 0.0f, 0.0f}, b{0.1f, 0.0f, 0.0f};
    // Its game stopped between them: speed x span (0.5 m) far over 3 x the chord + 0.05 m.
    const bl::Point stop = bl::Hermite(a, b, {10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, 0.25f, 50'000);
    CHECK(stop.position[0] == doctest::Approx(0.025f));
    CHECK(stop.velocity[0] == doctest::Approx(2.0f));
    // A still object's 1 s samples: over 150 ms.
    const bl::Point slow = bl::Hermite(a, b, {0.1f, 0.0f, 0.0f}, {0.1f, 0.0f, 0.0f}, 0.25f, 1'000'000);
    CHECK(slow.position[0] == doctest::Approx(0.025f));
    // A velocity against the chord never takes the curve past a sample (monotone).
    for (float f = 0.0f; f <= 1.0f; f += 0.05f) {
        const bl::Point p = bl::Hermite(a, {1.0f, 0.0f, 0.0f}, {-5.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}, f, 50'000);
        CHECK(p.position[0] >= -1e-6f);
        CHECK(p.position[0] <= 1.0f + 1e-6f);
    }
}

TEST_CASE("blend: the run-on keeps place and speed at its start, slows evenly and rests at T") {
    const bl::V3 p{1.0f, 2.0f, 3.0f}, v{20.0f, 0.0f, -10.0f};
    const bl::Point s = bl::RunOn(p, v, 0, 150'000);
    CHECK(s.position[0] == doctest::Approx(1.0f));
    CHECK(s.velocity[0] == doctest::Approx(20.0f));
    const bl::Point near = bl::RunOn(p, v, 1'000, 150'000);
    CHECK(near.position[0] == doctest::Approx(1.0f + 20.0f * 0.001f).epsilon(0.01));
    const bl::Point end = bl::RunOn(p, v, 150'000, 150'000);
    CHECK(end.position[0] == doctest::Approx(1.0f + 20.0f * 0.075f));  // half the old full-speed distance
    CHECK(end.position[2] == doctest::Approx(3.0f - 10.0f * 0.075f));
    CHECK(end.velocity[0] == doctest::Approx(0.0f));
    const bl::Point later = bl::RunOn(p, v, 900'000, 150'000);
    CHECK(later.position[0] == doctest::Approx(end.position[0]));  // rests: no cliff, no further run
    // Each frame moves less than the one before (never a stop then a jump).
    float before = 1e9f;
    for (std::uint64_t at = 16'667; at <= 150'000; at += 16'667) {
        const float step = bl::RunOn(p, v, at, 150'000).position[0] - bl::RunOn(p, v, at - 16'667, 150'000).position[0];
        CHECK(step <= before + 1e-6f);
        CHECK(step >= 0.0f);
        before = step;
    }
}

TEST_CASE("blend: a jump goes into an offset that halves every 60 ms and is gone under 5 mm") {
    bl::JumpBlend j;
    CHECK(j.Draw({0.0f, 0.0f, 0.0f}, {}, 0.0f, 1'000'000, bl::kBlendMaxM)[0] == 0.0f);  // first: no offset
    // The target jumps 1 m while its owner says it stands: drawn where it was.
    const bl::V3 at = j.Draw({1.0f, 0.0f, 0.0f}, {}, 0.0f, 1'016'667, bl::kBlendMaxM);
    CHECK(at[0] == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(j.blends == 1);
    CHECK(j.Draw({1.0f, 0.0f, 0.0f}, {}, 0.0f, 1'076'667, bl::kBlendMaxM)[0] == doctest::Approx(0.5f).epsilon(0.001));
    CHECK(j.Draw({1.0f, 0.0f, 0.0f}, {}, 0.0f, 1'136'667, bl::kBlendMaxM)[0] == doctest::Approx(0.75f).epsilon(0.001));
    // 1 m x 0.5^(8) = 3.9 mm: gone.
    CHECK(j.Draw({1.0f, 0.0f, 0.0f}, {}, 0.0f, 1'496'667, bl::kBlendMaxM)[0] == 1.0f);
    CHECK(j.offset == bl::V3{});
}

TEST_CASE("blend: a move its speed explains is no jump, one of max or more is shown at once") {
    bl::JumpBlend j;
    j.Draw({0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}, 6.0f, 0, bl::kBlendMaxM);
    CHECK(j.Draw({0.1f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}, 6.0f, 16'667, bl::kBlendMaxM)[0] == doctest::Approx(0.1f));
    CHECK(j.blends == 0);
    CHECK(j.Draw({3.2f, 0.0f, 0.0f}, {}, 0.0f, 33'333, bl::kBlendMaxM)[0] == doctest::Approx(3.2f));  // a warp
    CHECK(j.jumps == 1);
    CHECK(j.blends == 0);
    // A boss or part blends up to 6 m.
    bl::JumpBlend boss;
    boss.Draw({0.0f, 0.0f, 0.0f}, {}, 0.0f, 0, bl::kBlendMaxBossM);
    CHECK(boss.Draw({4.0f, 0.0f, 0.0f}, {}, 0.0f, 16'667, bl::kBlendMaxBossM)[0] == doctest::Approx(0.0f).epsilon(0.001));
    // Reset: the next draw is a first placement.
    boss.Reset();
    CHECK(boss.Draw({9.0f, 0.0f, 0.0f}, {}, 0.0f, 33'333, bl::kBlendMaxBossM)[0] == 9.0f);
}

TEST_CASE("blend: the shown speed is the target's plus the offset's decay") {
    bl::JumpBlend j;
    j.Draw({0.0f, 0.0f, 0.0f}, {}, 0.0f, 0, bl::kBlendMaxM);
    bl::V3 v{};
    j.Draw({1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, 0.0f, 16'667, bl::kBlendMaxM, &v);
    // offset ~ -1 m: it closes at ln2 / 60 ms x 1 m ~ 11.55 m/s on top of 2 m/s.
    CHECK(v[0] == doctest::Approx(2.0f + 11.55f * -j.offset[0]).epsilon(0.01));
}

namespace {
bl::Q4 Yaw(float deg) {
    const float h = deg / 57.29578f / 2.0f;
    return {0.0f, std::sin(h), 0.0f, std::cos(h)};
}
float YawOf(const bl::Q4& q) { return 2.0f * std::atan2(q[1], q[3]) * 57.29578f; }
}  // namespace

TEST_CASE("blend: a turn its samples do not explain goes into an offset that halves every 60 ms") {
    bl::JumpBlend j;
    const auto draw = [&j](float deg, float rate_deg, std::uint64_t now, float x = 0.0f) {
        j.Draw({x, 0.0f, 0.0f}, {}, 0.0f, now, bl::kBlendMaxM);
        return YawOf(j.Turn(Yaw(deg), rate_deg / 57.29578f, now));
    };
    CHECK(draw(10.0f, 0.0f, 1'000'000) == doctest::Approx(10.0f));  // first: shown where it is
    CHECK(draw(50.0f, 0.0f, 1'016'667) == doctest::Approx(10.0f).epsilon(0.01));
    CHECK(draw(50.0f, 0.0f, 1'076'667) == doctest::Approx(30.0f).epsilon(0.01));
    CHECK(draw(50.0f, 0.0f, 1'136'667) == doctest::Approx(40.0f).epsilon(0.01));
    CHECK(draw(50.0f, 0.0f, 1'700'000) == doctest::Approx(50.0f));
    // Explained (120 degrees a second), or under the slack: no offset.
    CHECK(draw(52.0f, 120.0f, 1'716'667) == doctest::Approx(52.0f));
    CHECK(draw(53.5f, 0.0f, 1'733'333) == doctest::Approx(53.5f));
    // A teleport turns at once with its place; after Reset the next is a first placement.
    CHECK(draw(140.0f, 0.0f, 1'750'000, 9.0f) == doctest::Approx(140.0f));
    j.Reset();
    CHECK(draw(20.0f, 0.0f, 1'766'667, 9.0f) == doctest::Approx(20.0f));
}

TEST_CASE("blend: a turn's jump is taken up the short way round, whatever the quaternions' signs") {
    bl::JumpBlend j;
    j.Draw({}, {}, 0.0f, 0, bl::kBlendMaxM);
    j.Turn(Yaw(170.0f), 0.0f, 0);
    bl::Q4 to = Yaw(-170.0f);  // 20 degrees on
    for (float& c : to) c = -c;
    j.Draw({}, {}, 0.0f, 60'000, bl::kBlendMaxM);
    CHECK(bl::Angle(bl::Mul(j.Turn(to, 0.0f, 60'000), bl::Conj(Yaw(170.0f)))) < 0.01f);
    j.Draw({}, {}, 0.0f, 120'000, bl::kBlendMaxM);
    CHECK(bl::Angle(bl::Mul(j.Turn(to, 0.0f, 120'000), bl::Conj(Yaw(180.0f)))) < 0.01f);
}

TEST_CASE("blend: a copy that rested moves from one send step before its next sample, a moving one from its last") {
    CHECK(bl::HeldFrom(1'000'000, 2'000'000, true, 50'000) == 1'950'000);
    CHECK(bl::HeldFrom(1'000'000, 2'000'000, false, 50'000) == 1'000'000);
    CHECK(bl::HeldFrom(1'000'000, 1'150'000, true, 50'000) == 1'000'000);
}
