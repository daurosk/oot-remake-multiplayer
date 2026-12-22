// fix-owner-spectate-camera-low-0152: a fully dead player's view of the one they watch (lichii/hook/coop_spectate_view.h).
#include <doctest/doctest.h>

#include <cmath>
#include <limits>

#include "coop_spectate_view.h"

using namespace CoopSpectateView;

namespace {

struct CamView {
    double eye[3];
    double target[3];
};

double Distance(const CamView& v) {
    return std::hypot(v.eye[0] - v.target[0], v.eye[1] - v.target[1], v.eye[2] - v.target[2]);
}

// Never from below: the aim and the eye over the watched player's feet, the eye over the aim.
void CheckFromAbove(const CamView& v, const Vec3& watched) {
    CHECK(v.target[1] >= watched[1] + kMinAimM - 1e-4);
    CHECK(v.eye[1] >= v.target[1] + kMinDownSin * Distance(v) - 1e-4);
    CHECK(Distance(v) >= kMinDistanceM - 1e-4);
}

}  // namespace

TEST_CASE("spectate view: a normal view of our Link is only moved, to the bit") {
    const Vec3 ours{10.0f, 2.0f, -5.0f}, watched{-3.5f, 7.25f, 40.0f};
    CamView v{{10.0, 5.5, -1.0}, {10.0, 3.4, -5.0}};
    CamView want = v;
    for (std::size_t i = 0; i < 3; ++i) {
        want.eye[i] += watched[i] - ours[i];
        want.target[i] += watched[i] - ours[i];
    }
    CHECK_FALSE(Onto(v.eye, v.target, ours, watched).Any());
    for (int i = 0; i < 3; ++i) {
        CHECK(v.eye[i] == want.eye[i]);
        CHECK(v.target[i] == want.target[i]);
    }
}

TEST_CASE("spectate view: a low view beside our lying Link is not a view from below the watched player") {
    const Vec3 ours{0.0f, 0.0f, 0.0f};
    // The same floor, another floor above, a floor below.
    for (const Vec3& watched : {Vec3{5.0f, 0.0f, 5.0f}, Vec3{5.0f, 12.0f, 5.0f}, Vec3{5.0f, -12.0f, 5.0f}}) {
        CamView low{{0.0, 0.2, 4.0}, {0.0, 0.3, 0.0}};  // near the ground, looking up at the lying body
        CHECK(Onto(low.eye, low.target, ours, watched).Any());
        CheckFromAbove(low, watched);
        CamView pit{{0.0, -3.0, 1.0}, {0.0, 1.4, 0.0}};  // tilted up from a drop beside our body
        const double was = Distance(pit);
        CHECK(Onto(pit.eye, pit.target, ours, watched).pitch);
        CheckFromAbove(pit, watched);
        CHECK(Distance(pit) == doctest::Approx(was));
        CamView wall{{0.0, 1.5, 0.3}, {0.0, 1.4, 0.0}};  // pulled in close by a wall at our body
        CHECK(Onto(wall.eye, wall.target, ours, watched).distance);
        CheckFromAbove(wall, watched);
    }
}

TEST_CASE("spectate view: raising the eye keeps the way the player turned the camera") {
    CamView v{{3.0, 0.1, 4.0}, {0.0, 1.4, 0.0}};
    CHECK(Onto(v.eye, v.target, Vec3{}, Vec3{}).pitch);
    CHECK((v.eye[0] - v.target[0]) / (v.eye[2] - v.target[2]) == doctest::Approx(0.75));
}

TEST_CASE("spectate view: no turn to keep, or values not finite") {
    CamView same{{0.0, 1.4, 0.0}, {0.0, 1.4, 0.0}};
    Onto(same.eye, same.target, Vec3{}, Vec3{});
    CheckFromAbove(same, Vec3{});
    CamView under{{0.0, -4.0, 0.0}, {0.0, 1.4, 0.0}};
    Onto(under.eye, under.target, Vec3{}, Vec3{});
    CheckFromAbove(under, Vec3{});
    CamView bad{{0.0, std::numeric_limits<double>::quiet_NaN(), 0.0}, {0.0, 0.1, 0.0}};
    CHECK_FALSE(Onto(bad.eye, bad.target, Vec3{}, Vec3{1.0f, 0.0f, 0.0f}).Any());
    CHECK(bad.target[0] == 1.0);
}

TEST_CASE("spectate view: the log line is said at the start, then on a change at most every 5 s") {
    LogGate gate;
    const Fixed none{}, aim{true, false, false};
    CHECK(gate.Step(none, 100));
    CHECK_FALSE(gate.Step(none, 90'000));
    CHECK(gate.Step(aim, 90'000));
    CHECK_FALSE(gate.Step(none, 90'001));
    CHECK(gate.Step(none, 90'000 + LogGate::kLogMs));
    gate.Off();
    CHECK(gate.Step(none, 95'001));
}
