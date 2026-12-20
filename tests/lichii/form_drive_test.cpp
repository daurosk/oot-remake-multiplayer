// Tests for the form drive's pure part (lichii/hook/coop_form_drive.cpp, owner8 form control phase 1,
// reports/design-owner8-form-control-2.md build step 1 with review rule B1: the turn starts from the body's facing).
#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include "coop_form_drive.h"

using namespace CoopFormDrive;

namespace {
constexpr float kPi = 3.14159265358979323846f;
float Rad(float deg) { return deg * kPi / 180.0f; }
float YawOf(const std::array<float, 3>& d) { return std::atan2(d[0], d[2]); }
}  // namespace

TEST_CASE("form drive (a): stick at 90 deg from the facing reaches it in 4 frames, each step at most 24 deg") {
    float facing = 0.0f;
    const float stick = Rad(90.0f);
    int frames = 0;
    for (; frames < 10 && AngleDeg(facing, stick) > 0.01f; ++frames) {
        In in;
        in.held = true;
        in.stick_yaw = stick;
        in.facing_yaw = facing;
        in.turn_deg = 24.0f;
        in.rest_verb = true;
        const Out o = Step(in);
        REQUIRE(o.want == Want::head);
        CHECK(std::hypot(o.dir[0], o.dir[2]) == doctest::Approx(1.0f));
        CHECK(o.dir[1] == 0.0f);
        const float next = YawOf(o.dir);
        CHECK(AngleDeg(next, facing) <= 24.0f + 1e-3f);  // (B1: never more than turn_deg off the facing)
        facing = next;  // (the body follows the head this test: the real facing is the game's)
    }
    CHECK(frames == 4);
}

TEST_CASE("form drive (a): the turn goes the short way round and a lagging facing still bounds the head") {
    In in;
    in.held = true;
    in.facing_yaw = Rad(170.0f);
    in.stick_yaw = Rad(-170.0f);
    const Out o = Step(in);
    REQUIRE(o.want == Want::head);
    CHECK(AngleDeg(YawOf(o.dir), Rad(-170.0f)) < 0.01f);  // (20 deg apart across 180: reached at once)
    // A facing that does not follow: every frame's head stays within 24 deg of it (no drift past the turn test).
    in.facing_yaw = 0.0f;
    in.stick_yaw = Rad(180.0f);
    for (int f = 0; f < 30; ++f) {
        CHECK(AngleDeg(YawOf(Step(in).dir), 0.0f) <= 24.0f + 1e-3f);
    }
    // A kind's own smaller angle is used; 0 = the default.
    in.turn_deg = 8.0f;
    CHECK(AngleDeg(YawOf(Step(in).dir), 0.0f) == doctest::Approx(8.0f).epsilon(0.001));
    in.turn_deg = 0.0f;
    CHECK(AngleDeg(YawOf(Step(in).dir), 0.0f) == doctest::Approx(kTurnDegPerFrame).epsilon(0.001));
}

TEST_CASE("form drive (b): stick at rest with a rest verb asks the stop on every frame") {
    In in;
    in.rest_verb = true;
    int stops = 0;
    for (int f = 0; f < 100; ++f) {
        const Out o = Step(in);
        if (o.want == Want::stop && o.dir == std::array<float, 3>{}) {
            ++stops;
        }
    }
    CHECK(stops == 100);
}

TEST_CASE("form drive (c): busy asks nothing, held or at rest") {
    In in;
    in.busy = true;
    in.rest_verb = true;
    CHECK(Step(in).want == Want::none);
    in.held = true;
    in.stick_yaw = 1.0f;
    in.facing_yaw = 0.0f;
    CHECK(Step(in).want == Want::none);
}

TEST_CASE("form drive (d): a hop kind is never headed while moving, stopped at rest") {
    In in;
    in.hop_now = true;
    in.held = true;
    in.stick_yaw = 1.0f;
    in.facing_yaw = 0.0f;
    in.rest_verb = true;
    CHECK(Step(in).want == Want::none);
    in.held = false;
    CHECK(Step(in).want == Want::stop);
}

TEST_CASE("form drive (e): stick at rest during Fall / Land (no rest verb) asks nothing, unread yaws ask nothing") {
    In in;
    in.rest_verb = false;
    CHECK(Step(in).want == Want::none);
    in.held = true;
    in.stick_yaw = 1.0f;
    CHECK(Step(in).want == Want::none);  // (facing unread)
    in.facing_yaw = 0.0f;
    in.stick_yaw.reset();
    CHECK(Step(in).want == Want::none);  // (stick yaw unread)
}

TEST_CASE("form drive (f): the probes print frames 0/3/6/12/30 and 0/3/6/12/60 of a run, at most 8 lines") {
    Probe walk(kWalkProbeAt);
    std::vector<std::uint32_t> printed;
    for (int f = 0; f < 40; ++f) {
        if (const auto n = walk.Step(true)) {
            printed.push_back(*n);
        }
    }
    CHECK(printed == std::vector<std::uint32_t>{0, 3, 6, 12, 30});
    CHECK_FALSE(walk.Step(false));  // (run over)
    printed.clear();
    for (int run = 0; run < 3; ++run) {
        for (int f = 0; f < 70; ++f) {
            if (const auto n = walk.Step(true)) {
                printed.push_back(*n);
            }
        }
        walk.Step(false);
    }
    CHECK(printed.size() == 3);  // (5 + 3 = the cap of 8 a form)
    Probe rest(kRestProbeAt);
    printed.clear();
    for (int f = 0; f < 70; ++f) {
        if (const auto n = rest.Step(true)) {
            printed.push_back(*n);
        }
    }
    CHECK(printed == std::vector<std::uint32_t>{0, 3, 6, 12, 60});
    rest.Reset();
    CHECK(rest.Step(true) == std::optional<std::uint32_t>(0));
}

TEST_CASE("form drive: only the proven controller class and slot are called") {
    constexpr std::uint64_t main = 0x8000000;
    const std::uint64_t vt = main + addr::kControllerVtable;
    CHECK(CallOk(main, vt, main + 0x539e20, Want::head));
    CHECK(CallOk(main, vt, main + 0x539cd0, Want::stop));
    CHECK_FALSE(CallOk(main, vt, main + 0x539cd0, Want::head));  // (the wrong slot for the want)
    CHECK_FALSE(CallOk(main, vt + 8, main + 0x539e20, Want::head));  // (another class)
    CHECK_FALSE(CallOk(main, vt, main + 0x539e20, Want::none));
    CHECK_FALSE(CallOk(0, vt, main + 0x539e20, Want::head));
    // The offsets as the dump reads them: the mover is a pointer at cct+0x28; speed +0x1d8, direction +0x1c0.
    CHECK(addr::kMover == 0x28);
    CHECK(addr::kMoverSpeed == 0x1d8);
    CHECK(addr::kMoverDir == 0x1c0);
    CHECK(addr::kChain == std::array<std::uint64_t, 5>{0x270, 0x50, 0x20, 0x10, 8});
}

TEST_CASE("form move P1b: from rest, the stick straight behind turns the head round in 8 frames, the same side, then holds") {
    for (const float stick : {kPi, kPi - 1e-4f, -kPi + 1e-4f}) {
        CAPTURE(stick);
        float facing = 0.0f;
        int reached = -1;
        float side = 0.0f;
        for (int f = 0; f < 12; ++f) {
            In in;
            in.held = true;
            in.stick_yaw = stick;
            in.facing_yaw = facing;
            in.turn_deg = 0.0f;  // (0: kTurnDegPerFrame, 24)
            in.rest_verb = true;
            const Out o = Step(in);
            REQUIRE(o.want == Want::head);
            const float next = YawOf(o.dir);
            CHECK(AngleDeg(next, facing) <= 24.0f + 1e-3f);
            // the signed step (wrapped to -pi..pi): never flips side while turning
            float d = next - facing;
            while (d > kPi) d -= 2.0f * kPi;
            while (d < -kPi) d += 2.0f * kPi;
            if (reached < 0 && std::fabs(d) > 1e-3f) {
                if (side == 0.0f) {
                    side = d > 0 ? 1.0f : -1.0f;
                }
                CHECK((d > 0 ? 1.0f : -1.0f) == side);
            }
            facing = next;
            if (reached < 0 && AngleDeg(facing, stick) < 0.01f) {
                reached = f + 1;
            }
        }
        CHECK(reached > 0);
        CHECK(reached <= 8);
        CHECK(AngleDeg(facing, stick) < 0.01f);  // (held there)
    }
}
