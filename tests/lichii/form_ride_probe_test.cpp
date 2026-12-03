// Tests for the design-342-forms F0 probe's rules (lichii/hook/coop_form_ride_probe.h).
#include <doctest/doctest.h>

#include <cmath>
#include <string>

#include "coop_form_ride_probe.h"

using namespace CoopFormRideProbe;

namespace {

Frame Link() {
    Frame f;
    f.link = true;
    f.rider_state = 0;
    f.ours = Vec3{0, 0, 0};
    f.verb = 0;
    return f;
}

// Runs n frames of f; the last step's Do.
Do Run(Probe& p, const Frame& f, int n, std::string* said = nullptr) {
    Do d = Do::nothing;
    for (int i = 0; i < n; ++i) {
        std::string say;
        d = p.Step(f, &say);
        if (said != nullptr && !say.empty()) *said += say + "\n";
        if (d != Do::nothing) return d;
    }
    return d;
}

// Settles, starts the form and binds; returns the probe at the ride call.
void ToRide(Probe& p) {
    Frame f = Link();
    REQUIRE(Run(p, f, kLinkSettleFrames + 5) == Do::start_form);
    f.form_live = true;
    f.form = Vec3{0, 0, 0};
    REQUIRE(Run(p, f, 1) == Do::nothing);  // live: the ready wait starts
    REQUIRE(Run(p, f, kFormReadyFrames + 5) == Do::bind);
    REQUIRE(p.Step(f, nullptr) == Do::ride);
    CHECK(p.Holding());
}

Frame Riding() {
    Frame f = Link();
    f.form_live = true;
    f.form = Vec3{0, 0, 0};
    f.riding_any = f.riding_form = true;
    return f;
}

}  // namespace

TEST_CASE("form ride probe: the env switch") {
    CHECK_FALSE(ConfigFromEnv(nullptr));
    CHECK_FALSE(ConfigFromEnv(""));
    CHECK_FALSE(ConfigFromEnv("3"));
    CHECK_FALSE(ConfigFromEnv("0:fly"));
    CHECK_FALSE(ConfigFromEnv("01"));
    const auto s2 = ConfigFromEnv("2");
    REQUIRE(s2);
    CHECK(s2->mode == Mode::seat);
    CHECK(s2->seat == 2);
    CHECK(s2->end == End::off);
    CHECK(ConfigFromEnv("1:delete")->end == End::del);
    CHECK(ConfigFromEnv("0:void")->end == End::void_out);
    CHECK(ConfigFromEnv("0:stay")->end == End::stay);
    CHECK(ConfigFromEnv("buttons")->mode == Mode::buttons);
    CHECK(ConfigFromEnv("pvp")->mode == Mode::pvp);
}

TEST_CASE("form ride probe: one ride call, wait while pending, never a 2nd call, a stuck ride asks get-off before unbind") {
    Probe p(Config{Mode::seat, 1, End::off});
    ToRide(p);
    Frame f = Link();
    f.form_live = true;
    f.rider_state = 1;  // pending
    CHECK(Run(p, f, kMountFrames - 2) == Do::nothing);
    std::string said;
    CHECK(Run(p, f, 5, &said) == Do::get_off);  // never an unbind while state 1
    CHECK(said.find("NO-GO item 1") != std::string::npos);
    CHECK(Run(p, f, kIdleWaitFrames - 1) == Do::nothing);  // still pending: no unbind
    f.rider_state = 0;
    p = Probe(Config{Mode::seat, 1, End::off});
    ToRide(p);
    f.rider_state = 1;
    Run(p, f, kMountFrames + 1);
    f.rider_state = 0;
    CHECK(p.Step(f, nullptr) == Do::unbind);  // idle again: unbind
    CHECK(p.Now() == Probe::Stage::done);
}

TEST_CASE("form ride probe: the get-off run: walk, Walk ask, side BasicAttack, lock window, get-off, unbind") {
    Probe p(Config{Mode::seat, 0, End::off});
    ToRide(p);
    Frame f = Riding();
    std::string said;
    CHECK(Run(p, f, 1, &said) == Do::nothing);
    CHECK(said.find("RIDING") != std::string::npos);
    CHECK(Run(p, f, kWalkFrames + 2) == Do::ask_walk);
    CHECK(Run(p, f, kAskGapFrames + 2) == Do::ask_attack);
    CHECK(Run(p, f, kAskGapFrames + 2) == Do::nothing);
    CHECK(p.Now() == Probe::Stage::lock);
    CHECK(Run(p, f, kLockFrames + 2) == Do::get_off);
    Frame off = Link();
    off.form_live = true;
    CHECK(Run(p, off, 1) == Do::nothing);  // got off -> idle
    CHECK(p.Step(off, nullptr) == Do::unbind);
    CHECK_FALSE(p.Holding());
}

TEST_CASE("form ride probe: delete while ridden asks no get-off, void waits for the form to go") {
    Probe d(Config{Mode::seat, 0, End::del});
    ToRide(d);
    Frame f = Riding();
    Run(d, f, 1);
    CHECK(Run(d, f, kWalkFrames + 2) == Do::ask_walk);
    CHECK(Run(d, f, kAskGapFrames + 2) == Do::ask_attack);
    Run(d, f, kAskGapFrames + 2);
    CHECK(Run(d, f, kLockFrames + 2) == Do::delete_form);

    Probe v(Config{Mode::seat, 0, End::void_out});
    ToRide(v);
    Run(v, f, 1);
    Run(v, f, kWalkFrames + 2);
    Run(v, f, kAskGapFrames + 2);
    Run(v, f, kAskGapFrames + 2);
    CHECK(Run(v, f, kLockFrames + 2) == Do::nothing);
    CHECK(v.Now() == Probe::Stage::until_gone);
    Frame gone = Link();
    std::string said;
    v.Step(gone, &said);
    CHECK(said.find("item 5a: the form gone=1") != std::string::npos);
    CHECK(v.Now() == Probe::Stage::after);
}

TEST_CASE("form ride probe: stay skips the walk and the asks") {
    Probe p(Config{Mode::seat, 2, End::stay});
    ToRide(p);
    Frame f = Riding();
    Run(p, f, 1);
    CHECK(p.Now() == Probe::Stage::stay);
    CHECK(Run(p, f, kStayFrames + 2) == Do::get_off);
}

TEST_CASE("form ride probe: a rider that lets go by itself goes to the after-watch, no get-off") {
    Probe p(Config{Mode::seat, 0, End::off});
    ToRide(p);
    Frame f = Riding();
    Run(p, f, 10);
    Frame let = Link();
    let.form_live = true;
    std::string said;
    CHECK(p.Step(let, &said) == Do::nothing);
    CHECK(said.find("LET GO") != std::string::npos);
    CHECK(p.Now() == Probe::Stage::after);
}

TEST_CASE("form ride probe: pvp makes the copy, asks BasicAttack 3 times, then watches the swings") {
    Probe p(Config{Mode::pvp, 0, End::off});
    Frame f = Link();
    CHECK(Run(p, f, kLinkSettleFrames + 5) == Do::spawn_copy);
    f.form_live = true;
    CHECK(Run(p, f, kFormReadyFrames + 5) == Do::copy_attack);
    CHECK(Run(p, f, kPvpAskGapFrames + 2) == Do::copy_attack);
    CHECK(Run(p, f, kPvpAskGapFrames + 2) == Do::copy_attack);
    CHECK(p.CopyAsks() == 3);
    CHECK(Run(p, f, kPvpAskGapFrames + 2) == Do::nothing);
    CHECK(p.Now() == Probe::Stage::pvp_swing);
    CHECK_FALSE(p.Holding());
}

TEST_CASE("form ride probe: buttons mode never starts a form") {
    Probe p(Config{Mode::buttons, 0, End::off});
    CHECK(Run(p, Link(), kLinkSettleFrames + 100) == Do::nothing);
    CHECK(p.Now() == Probe::Stage::watch);
}

TEST_CASE("form ride probe: the side point is 90 degrees off the facing") {
    const Vec3 at{1, 2, 3};
    const Vec3 s = Probe::SidePoint(at, 0.0f, 1.0f);  // facing +z
    CHECK(s[1] == doctest::Approx(2));
    CHECK(std::abs((s[0] - at[0]) * 0.0f + (s[2] - at[2]) * 1.0f) < 1e-4f);  // perpendicular
    CHECK(std::hypot(s[0] - at[0], s[2] - at[2]) == doctest::Approx(kSideM));
}
