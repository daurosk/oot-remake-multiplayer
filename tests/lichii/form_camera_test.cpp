// Tests for the form camera's pure part (lichii/hook/coop_form_camera.cpp, row 458, design-forms-camera-458 phase 1).
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <optional>

#include "coop_enemy_forms_kinds.h"
#include "coop_form_camera.h"

using namespace CoopFormCamera;

namespace {

// The game's view: target at Link's place, eye `distance` metres behind and above it (direction (0, 0.6, 0.8)).
struct CamView {
    double eye[3];
    double target[3];
};

CamView GameView(double distance) {
    return CamView{{10.0, 2.0 + 0.6 * distance, -5.0 + 0.8 * distance}, {10.0, 2.0, -5.0}};
}

}  // namespace

TEST_CASE("form camera: Link-sized kinds and smaller keep the game's camera exactly") {
    for (float r : {0.0f, 1.4f, 1.99f, 2.0f}) {
        const Factors f = FromRadius(r);
        CHECK(f.k == 1.0f);
        CHECK(f.h == 0.0f);
        CHECK(f.AtRest());
        CamView v = GameView(5.0);
        const CamView before = v;
        CHECK_FALSE(Apply(v.eye, v.target, f));
        for (int i = 0; i < 3; ++i) {
            CHECK(v.eye[i] == before.eye[i]);       // (bit for bit)
            CHECK(v.target[i] == before.target[i]);
        }
    }
    CHECK(FromRadius(std::numeric_limits<float>::quiet_NaN()).AtRest());
}

TEST_CASE("form camera: the big kinds' factors from their size") {
    const Factors moblin = FromRadius(3.8f);
    CHECK(moblin.k == doctest::Approx(1.9f));
    CHECK(moblin.h == doctest::Approx(0.63f));
    const Factors octo = FromRadius(5.5f);
    CHECK(octo.k == doctest::Approx(2.6f));  // (capped from 2.75)
    CHECK(octo.h == doctest::Approx(1.2f));  // (capped from 1.225)
    const Factors wolfos = FromRadius(2.5f);
    CHECK(wolfos.k == doctest::Approx(1.25f));
    // Every kind in the table: k in [1, kMaxFactor], h in [0, kMaxHeightM], never a zoom in.
    for (const auto& kind : CoopEnemyForms::kKinds) {
        const Factors f = FromRadius(kind.camera_radius_m);
        CHECK(f.k >= 1.0f);
        CHECK(f.k <= kMaxFactor);
        CHECK(f.h >= 0.0f);
        CHECK(f.h <= kMaxHeightM);
    }
}

TEST_CASE("form camera: the stretch keeps the game's direction, moves the target only up") {
    CamView v = GameView(5.0);  // (in the open: past kWallNearM + kWallSpanM, the whole factor)
    const CamView before = v;
    Used used;
    REQUIRE(Apply(v.eye, v.target, FromRadius(3.8f), &used));
    CHECK(used.game_distance_m == doctest::Approx(5.0));
    CHECK(used.k == doctest::Approx(1.9));
    CHECK(used.h == doctest::Approx(0.63));
    // T' = T + (0, h, 0)
    CHECK(v.target[0] == before.target[0]);
    CHECK(v.target[1] == doctest::Approx(before.target[1] + 0.63));
    CHECK(v.target[2] == before.target[2]);
    // E' - T' = (E - T) * k: parallel, same way, k times as long
    for (int i = 0; i < 3; ++i) {
        CHECK(v.eye[i] - v.target[i] == doctest::Approx((before.eye[i] - before.target[i]) * 1.9));
    }
}

TEST_CASE("form camera: the wall rule (the game's own eye pulled in near a wall gets little or nothing more)") {
    const Factors f = FromRadius(3.8f);
    {
        CamView v = GameView(kWallNearM);
        const CamView before = v;
        Used used;
        CHECK_FALSE(Apply(v.eye, v.target, f, &used));  // 1.5 m: untouched
        CHECK(used.k == doctest::Approx(1.0));
        CHECK(v.eye[1] == before.eye[1]);
        CHECK(v.target[1] == before.target[1]);
    }
    {
        CamView v = GameView(kWallNearM + kWallSpanM / 2);  // 2.5 m: half
        Used used;
        REQUIRE(Apply(v.eye, v.target, f, &used));
        CHECK(used.k == doctest::Approx(1.45));
        CHECK(used.h == doctest::Approx(0.315));
    }
    {
        CamView v = GameView(kWallNearM + kWallSpanM);  // 3.5 m: all of it
        Used used;
        REQUIRE(Apply(v.eye, v.target, f, &used));
        CHECK(used.k == doctest::Approx(1.9));
        CHECK(used.h == doctest::Approx(0.63));
    }
    CHECK(Near(0.0) == 0.0);
    CHECK(Near(100.0) == 1.0);
}

TEST_CASE("form camera: bad input leaves the game's view") {
    const Factors f = FromRadius(3.8f);
    CamView v = GameView(5.0);
    v.eye[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(Apply(v.eye, v.target, f));
    CamView w = GameView(5.0);
    w.target[2] = std::numeric_limits<double>::infinity();
    CHECK_FALSE(Apply(w.eye, w.target, f));
    CamView z = GameView(0.05);  // (the eye on the target)
    const CamView before = z;
    CHECK_FALSE(Apply(z.eye, z.target, f));
    CHECK(z.eye[1] == before.eye[1]);
    Factors bad;
    bad.k = std::numeric_limits<float>::quiet_NaN();
    CamView b = GameView(5.0);
    CHECK_FALSE(Apply(b.eye, b.target, bad));
    CHECK_FALSE(Apply(nullptr, b.target, f));
}

TEST_CASE("form camera: the glide in, out and form to form") {
    Glide g;
    // No form: rest.
    CHECK(g.Step(std::nullopt, false, 1000).AtRest());
    // A Moblin: start / half (smoothstep 0.5) / end over kGlideMs.
    Factors f = g.Step(3.8f, false, 2000);
    CHECK(f.k == doctest::Approx(1.0f));
    f = g.Step(3.8f, false, 2000 + kGlideMs / 2);
    CHECK(f.k == doctest::Approx(1.45f));
    CHECK(f.h == doctest::Approx(0.315f));
    f = g.Step(3.8f, false, 2000 + kGlideMs);
    CHECK(f.k == doctest::Approx(1.9f));
    CHECK(f.h == doctest::Approx(0.63f));
    CHECK(g.Step(3.8f, false, 9000).k == doctest::Approx(1.9f));
    // Form off: back to rest over kGlideMs, then exactly rest (Apply leaves the game's view).
    f = g.Step(std::nullopt, false, 10000);
    CHECK(f.k == doctest::Approx(1.9f));
    f = g.Step(std::nullopt, false, 10000 + kGlideMs / 2);
    CHECK(f.k == doctest::Approx(1.45f));
    f = g.Step(std::nullopt, false, 10000 + kGlideMs);
    CHECK(f.k == 1.0f);
    CHECK(f.h == 0.0f);
    CamView v = GameView(5.0);
    CHECK_FALSE(Apply(v.eye, v.target, f));
    // Form -> form: the new glide starts from the current value (no return to Link's in between).
    g.Step(3.8f, false, 20000);
    f = g.Step(3.8f, false, 20000 + kGlideMs / 2);
    REQUIRE(f.k == doctest::Approx(1.45f));
    f = g.Step(5.5f, false, 20000 + kGlideMs / 2);  // (Big Octo, mid-glide)
    CHECK(f.k == doctest::Approx(1.45f));
    f = g.Step(5.5f, false, 20000 + kGlideMs / 2 + kGlideMs);
    CHECK(f.k == doctest::Approx(2.6f));
    CHECK(f.h == doctest::Approx(1.2f));
    // A clock that went back (never under the start): the start value, no wrap.
    Glide h;
    h.Step(3.8f, false, 5000);
    CHECK(h.Now(4000).k == doctest::Approx(1.0f));
}

TEST_CASE("form camera: an event puts the game's camera back at once, no glide (amendment A1)") {
    Glide g;
    g.Step(3.8f, false, 0);
    REQUIRE(g.Step(3.8f, false, kGlideMs).k == doctest::Approx(1.9f));
    // The event: rest this very frame, and while it lasts.
    Factors f = g.Step(3.8f, true, kGlideMs + 16);
    CHECK(f.AtRest());
    CHECK(f.k == 1.0f);
    CHECK(g.Step(std::nullopt, true, kGlideMs + 32).AtRest());
    // The form ended with the event: after it, still rest (no glide out over the cutscene's end).
    CHECK(g.Step(std::nullopt, false, kGlideMs + 48).AtRest());
    // A form still on after an event: glides in again from rest.
    Glide e;
    e.Step(3.8f, false, 0);
    e.Step(3.8f, false, kGlideMs);
    e.Step(3.8f, true, 1000);
    f = e.Step(3.8f, false, 2000);
    CHECK(f.k == doctest::Approx(1.0f));
    CHECK(e.Step(3.8f, false, 2000 + kGlideMs).k == doctest::Approx(1.9f));
}

TEST_CASE("form camera: one log note per form, when its glide in ended, none for Link-sized kinds") {
    Glide g;
    g.Step(3.8f, false, 0);
    CHECK_FALSE(g.TakeSettled(kGlideMs - 1));
    CHECK(g.TakeSettled(kGlideMs));
    CHECK_FALSE(g.TakeSettled(kGlideMs + 16));  // (once)
    g.Step(std::nullopt, false, 1000);
    CHECK_FALSE(g.TakeSettled(5000));  // (back to rest: no note)
    g.Step(2.0f, false, 6000);
    CHECK_FALSE(g.TakeSettled(9000));  // (a Wolfos: Link's camera, nothing to say)
    g.Step(5.5f, false, 10000);
    CHECK(g.TakeSettled(10000 + kGlideMs));
    CHECK(g.Radius() == std::optional<float>(5.5f));
    CHECK(g.Target().k == doctest::Approx(2.6f));
    g.Step(3.8f, true, 20000);
    CHECK_FALSE(g.TakeSettled(30000));
}

// design-form-move P1 (6): the game's view moved onto the body by d = body - Link (E and T both), before the stretch.
TEST_CASE("form move P1: the view shift moves E and T by body - Link, not with an event, not over 3 m") {
    double eye[3] = {0, 3, -5}, target[3] = {0, 1, 0};
    double moved = 0;
    REQUIRE(CoopFormCamera::ShiftOnto(eye, target, {1.0f, 0.0f, 2.0f}, {0.0f, 0.0f, 0.0f}, false, &moved));
    CHECK(eye[0] == doctest::Approx(1.0));
    CHECK(eye[2] == doctest::Approx(-3.0));
    CHECK(target[0] == doctest::Approx(1.0));
    CHECK(target[1] == doctest::Approx(1.0));
    CHECK(target[2] == doctest::Approx(2.0));
    CHECK(moved == doctest::Approx(std::sqrt(5.0)));
    double e2[3] = {0, 3, -5}, t2[3] = {0, 1, 0};
    CHECK_FALSE(CoopFormCamera::ShiftOnto(e2, t2, {1.0f, 0.0f, 2.0f}, {0.0f, 0.0f, 0.0f}, true));  // an event
    CHECK_FALSE(CoopFormCamera::ShiftOnto(e2, t2, {3.1f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, false));  // over 3 m
    CHECK_FALSE(CoopFormCamera::ShiftOnto(e2, t2, {std::nanf(""), 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, false));
    CHECK(e2[0] == 0.0);  // (untouched)
    CHECK(t2[2] == 0.0);
}

TEST_CASE("form move P1: the camera's yaw is the flat direction of T - E, published as an atomic") {
    const double eye[3] = {0, 5, 0};
    const double ahead[3] = {0, 0, 10};
    const double right[3] = {10, 0, 0};
    const double above[3] = {0, -3, 0};
    CHECK(*CoopFormCamera::ViewYaw(eye, ahead) == doctest::Approx(0.0f));
    CHECK(*CoopFormCamera::ViewYaw(eye, right) == doctest::Approx(1.5707964f));
    CHECK_FALSE(CoopFormCamera::ViewYaw(eye, above));
    CoopFormCamera::PublishViewYaw(0.5f);
    CHECK(*CoopFormCamera::LatestViewYaw() == doctest::Approx(0.5f));
    CoopFormCamera::PublishViewYaw(std::nullopt);
    CHECK_FALSE(CoopFormCamera::LatestViewYaw());
}

TEST_CASE("form move P1: one 'form view' line per form, with the shift's mean and max") {
    CoopFormCamera::ShiftLog log;
    CHECK_FALSE(log.Step(0, std::nullopt));
    CHECK_FALSE(log.Step(0x10, 0.2));
    CHECK_FALSE(log.Step(0x10, 0.4));
    CHECK_FALSE(log.Step(0x10, std::nullopt));  // (an event frame: not counted)
    const auto line = log.Step(0, std::nullopt);
    REQUIRE(line);
    CHECK(*line == "form view: shift mean 0.30 max 0.40 m over 2 frames");
    CHECK_FALSE(log.Step(0, std::nullopt));
}
