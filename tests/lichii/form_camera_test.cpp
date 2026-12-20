// Tests for the form camera's pure part (lichii/hook/coop_form_camera.cpp, row 458, design-forms-camera-458 phase 1).
#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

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

TEST_CASE("form camera: the glide's leaf lock (design-thread-audit U2): 4 threads step it, settled said once") {
    Glide g;
    std::atomic<int> settled{0};
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (std::uint64_t now = 0; now <= 3 * kGlideMs; ++now) {
                Factors f;
                if (t % 2 == 0) {  // the view hook's call
                    const Glide::Frame fr = g.StepAll(3.8f, false, now);
                    f = fr.factors;
                    if (fr.settled) {
                        settled.fetch_add(1);
                        if (!(fr.target.k == doctest::Approx(1.9f)) || fr.radius != std::optional<float>(3.8f)) {
                            bad.fetch_add(1);
                        }
                    }
                } else {  // the per-method calls, each under the same lock
                    f = g.Step(3.8f, false, now);
                    if (g.TakeSettled(now)) {
                        settled.fetch_add(1);
                    }
                    (void)g.Target();
                    (void)g.Radius();
                    (void)g.Now(now);
                }
                if (!(f.k >= 1.0f && f.k <= 1.9f + 1e-4f && f.h >= 0.0f && f.h <= 0.63f + 1e-4f)) {
                    bad.fetch_add(1);
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    CHECK(settled.load() == 1);
    CHECK(bad.load() == 0);
    CHECK(g.Target().k == doctest::Approx(1.9f));
}

// design-form-move P1 (6): the game's view moved onto the body by d = body - Link (E and T both), before the stretch.
TEST_CASE("form move P1: the view shift moves E and T by body - Link, not with an event, not over 4.5 m") {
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
    CHECK_FALSE(CoopFormCamera::ShiftOnto(e2, t2, {4.6f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, false));  // over 4.5 m
    CHECK_FALSE(CoopFormCamera::ShiftOnto(e2, t2, {std::nanf(""), 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, false));
    CHECK(e2[0] == 0.0);  // (untouched)
    CHECK(t2[2] == 0.0);
}

// fix-form-lockon-camera-0144: a ZL hold stands Link up to 2.5 m out (kLockCapM), height on the line, a frame behind the
// body: 3.2 m (a capped hold, a run's frame and a slope) is still shifted (3.0 dropped it: the view jumped onto Link).
TEST_CASE("form lock-on camera: a capped hold's Link a run's frame behind is still shifted onto the body") {
    double eye[3] = {0, 3, -5}, target[3] = {0, 1, 0};
    double moved = 0;
    REQUIRE(CoopFormCamera::ShiftOnto(eye, target, {0.0f, 0.0f, 0.0f}, {0.0f, 0.8f, 3.1f}, false, &moved));
    CHECK(moved == doctest::Approx(std::sqrt(0.64 + 3.1 * 3.1)).epsilon(1e-5));
    CHECK(target[2] == doctest::Approx(-3.1));
}

namespace {
// The game's lock-on view of a Link at `link` locked on `lock`: the eye 4 m behind him on the line from the target,
// 2 m up, looking at his place 1 m up (only its yaw matters here: the bearing Link -> target).
void LockView(const std::array<float, 3>& link, const std::array<float, 3>& lock, double eye[3], double target[3]) {
    const double dx = lock[0] - link[0], dz = lock[2] - link[2];
    const double l = std::hypot(dx, dz);
    eye[0] = link[0] - dx / l * 4.0;
    eye[1] = link[1] + 2.0;
    eye[2] = link[2] - dz / l * 4.0;
    target[0] = link[0];
    target[1] = link[1] + 1.0;
    target[2] = link[2];
}
}  // namespace

// fix-form-lockon-camera-0144 (owner rc-0144-3): the game's lock-on view turns with hidden Link's bearing to the
// target; Link is r out toward it from the body's place a frame old, so moving, that bearing wobbles. Turned + shifted,
// the view is the one of a Link ON the body: its yaw is the body's bearing to the target, wherever Link stood.
TEST_CASE("form lock-on camera: the lock-on view turned to the body's bearing, the same for every Link place") {
    const std::array<float, 3> body{0.0f, 0.0f, 0.0f}, lock{0.0f, 0.0f, 10.0f};
    // Link 2.5 m out toward the target, as LockPlace puts him, but from the body's place a frame ago (two wobbles).
    const std::array<std::array<float, 3>, 3> links{{{0.0f, 0.0f, 2.5f}, {0.6f, 0.0f, 2.3f}, {-0.7f, 0.0f, 2.6f}}};
    for (const auto& link : links) {
        double eye[3], target[3];
        LockView(link, lock, eye, target);
        double deg = -1, moved = 0;
        REQUIRE(CoopFormCamera::TurnOnto(eye, target, body, link, lock, false, &deg));
        REQUIRE(CoopFormCamera::ShiftOnto(eye, target, body, link, false, &moved));
        const auto yaw = CoopFormCamera::ViewYaw(eye, target);
        REQUIRE(yaw);
        CHECK(*yaw == doctest::Approx(0.0f).epsilon(1e-4));  // (bearing body -> lock: straight +z)
        CHECK(target[0] == doctest::Approx(0.0).epsilon(1e-5));  // (T on the body, 1 m up)
        CHECK(target[1] == doctest::Approx(1.0));
        CHECK(target[2] == doctest::Approx(0.0).epsilon(1e-5));
        CHECK(std::hypot(eye[0] - target[0], eye[2] - target[2]) == doctest::Approx(4.0));  // (the game's distance)
        const double expect = std::fabs(std::atan2(-link[0], lock[2] - link[2])) * 180.0 / 3.14159265358979323846;
        CHECK(deg == doctest::Approx(expect).epsilon(1e-4));
    }
    // Without the turn (the old view): the wobbling Link's yaw went through (the revert's picture).
    double eye[3], target[3];
    LockView(links[1], lock, eye, target);
    REQUIRE(CoopFormCamera::ShiftOnto(eye, target, body, links[1], false));
    CHECK(std::fabs(*CoopFormCamera::ViewYaw(eye, target)) > 0.05f);
}

TEST_CASE("form lock-on camera: no turn with an event, a target too close or too far, or bad input") {
    const std::array<float, 3> body{0.0f, 0.0f, 0.0f}, link{0.5f, 0.0f, 2.5f};
    double eye[3] = {0, 3, -5}, target[3] = {0, 1, 0};
    CHECK_FALSE(CoopFormCamera::TurnOnto(eye, target, body, link, {0.0f, 0.0f, 10.0f}, true));    // an event
    CHECK_FALSE(CoopFormCamera::TurnOnto(eye, target, body, link, {0.2f, 0.0f, 0.3f}, false));    // on the body
    CHECK_FALSE(CoopFormCamera::TurnOnto(eye, target, body, link, {0.6f, 0.0f, 2.7f}, false));    // on Link
    CHECK_FALSE(CoopFormCamera::TurnOnto(eye, target, body, link, {0.0f, 0.0f, 41.0f}, false));   // a stale read
    CHECK_FALSE(CoopFormCamera::TurnOnto(eye, target, body, link, {std::nanf(""), 0.0f, 9.0f}, false));
    CHECK_FALSE(CoopFormCamera::TurnOnto(nullptr, target, body, link, {0.0f, 0.0f, 10.0f}, false));
    CHECK(eye[0] == 0.0);  // (untouched)
    CHECK(eye[2] == -5.0);
    CHECK(target[2] == 0.0);
    // Link already on the body's line: a turn of 0, the view as the game placed it.
    double e2[3] = {0, 3, -5}, t2[3] = {0, 1, 0}, deg = -1;
    REQUIRE(CoopFormCamera::TurnOnto(e2, t2, body, {0.0f, 0.0f, 2.5f}, {0.0f, 0.0f, 10.0f}, false, &deg));
    CHECK(deg == doctest::Approx(0.0));
    CHECK(e2[0] == doctest::Approx(0.0));
    CHECK(e2[2] == doctest::Approx(-5.0));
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
    // fix-form-lockon-camera-0144: the lock turns, counted apart, said at the end of the line.
    CHECK_FALSE(log.Step(0x20, 1.0, 2.0));
    CHECK_FALSE(log.Step(0x20, 2.0, 6.0));
    CHECK_FALSE(log.Step(0x20, 1.5));
    const auto turned = log.Step(0, std::nullopt);
    REQUIRE(turned);
    CHECK(*turned == "form view: shift mean 1.50 max 2.00 m over 3 frames; lock turn mean 4.0 max 6.0 deg over 2 frames");
}

// design-forms-camera-458 phase 2 (N2 guess): the stretch stays on a lock-on; the fallback eases it to rest.
TEST_CASE("form camera P2: a lock-on keeps the stretch unless the ease fallback is on") {
    const std::optional<float> big = 5.5f;
    CHECK(RadiusFor(big, false, false) == big);
    CHECK(RadiusFor(big, true, false) == big);     // (the guess: the game's lock framing, stretched)
    CHECK_FALSE(RadiusFor(big, true, true));       // (the fallback: rest while locked)
    CHECK(RadiusFor(big, false, true) == big);     // (no lock: the form's, either way)
    CHECK_FALSE(RadiusFor(std::nullopt, true, false));
    // Eased: the glide goes to rest in kGlideMs and comes back to the form's after the lock.
    Glide g;
    g.Step(big, false, 0);
    const Factors full = g.Step(big, false, kGlideMs + 1);
    CHECK(full.k > 2.5f);
    g.Step(RadiusFor(big, true, true), false, kGlideMs + 2);
    CHECK(g.Step(RadiusFor(big, true, true), false, 2 * kGlideMs + 3).AtRest());
    g.Step(RadiusFor(big, false, true), false, 2 * kGlideMs + 4);
    CHECK(g.Step(RadiusFor(big, false, true), false, 3 * kGlideMs + 5).k == doctest::Approx(full.k));
}

TEST_CASE("form follow camera 0144: the view shifts by the body's own step, never Link's lead swing") {
    const std::array<float, 3> link{10.35f, 0, 20};
    // no lead (a ZL hold, no form): Link's own place
    CHECK(FollowRef(link, std::nullopt) == link);
    // lead 0.35 m +x: the place he was put from
    const auto ref = FollowRef(link, std::array<float, 3>{0.35f, 0, 0});
    CHECK(ref[0] == doctest::Approx(10.0f));
    CHECK(ref[2] == doctest::Approx(20.0f));
    // the facing turns 90 deg between two frames, the body still: the old shift moved the view 0.49 m, the new one 0
    const std::array<float, 3> body{10, 0, 20};
    double e1[3] = {0, 2, 0}, t1[3] = {0, 1, 5}, e2[3] = {0, 2, 0}, t2[3] = {0, 1, 5};
    REQUIRE(ShiftOnto(e1, t1, body, FollowRef({10.35f, 0, 20}, std::array<float, 3>{0.35f, 0, 0}), false));
    REQUIRE(ShiftOnto(e2, t2, body, FollowRef({10, 0, 20.35f}, std::array<float, 3>{0, 0, 0.35f}), false));
    for (int i = 0; i < 3; ++i) CHECK(e1[i] == doctest::Approx(e2[i]));
    // a stale or bad lead: Link's own place
    CHECK(FollowRef(link, std::array<float, 3>{2.25f, 0, 0}) == link);
    CHECK(FollowRef(link, std::array<float, 3>{std::numeric_limits<float>::quiet_NaN(), 0, 0}) == link);
}
