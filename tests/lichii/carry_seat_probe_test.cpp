// SPDX-License-Identifier: GPL-3.0-or-later
//
// Carry seat P0 probe: the steps and the judge (lichii/hook/coop_carry_seat_probe.h).
#include <doctest/doctest.h>

#include <string>

#include "coop_carry_seat_probe.h"

namespace sp = CoopCarrySeatProbe;

namespace {

sp::Frame Held(float host_x, float gap = 0.0f, std::int32_t verb = 45) {
    sp::Frame f;
    f.riding_any = f.riding_host = true;
    f.host = sp::Vec3{host_x, 10.0f, 0.0f};
    f.ours = sp::Vec3{host_x + 0.3f + gap, 11.2f, 0.0f};
    f.verb = verb;
    f.rider_state = 1;
    return f;
}

sp::Frame Idle() {
    sp::Frame f;
    f.rider_state = 0;
    return f;
}

sp::Frame Found() {
    sp::Frame f;
    f.host_ok = true;
    return f;
}

// Runs a probe that rides at once and is held for the whole watch with `gap_at` giving each frame's extra gap.
std::string RunHeld(sp::Probe& p, float gap, std::int32_t verb, bool gets_off) {
    std::string say, last;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK(p.Step(sp::Frame{}, &say) == sp::Do::ride);
    sp::Do d = sp::Do::nothing;
    for (int i = 0; i < sp::kWatchFrames; ++i) {
        say.clear();
        d = p.Step(Held(0.01f * i, i > sp::kSettleFrames + 10 ? gap : 0.0f, verb), &say);
        if (!say.empty()) last = say;
    }
    CHECK(d == sp::Do::get_off);
    sp::Frame off;
    off.ours = sp::Vec3{1.0f, 10.0f, 0.0f};
    off.host = sp::Vec3{0.0f, 10.0f, 0.0f};
    off.riding_any = !gets_off;
    off.rider_state = gets_off ? 0 : 1;
    for (int i = 0; i <= sp::kOffFrames + 2 && p.Now() != sp::Probe::Stage::done; ++i) {
        say.clear();
        d = p.Step(off, &say);
        if (!say.empty()) last = say;
    }
    CHECK(d == (gets_off ? sp::Do::unbind : sp::Do::nothing));  // never an unbind while still riding
    return last;
}

}  // namespace

TEST_CASE("seat probe: env picks the seat, anything else is off") {
    CHECK(sp::SeatFromEnv(nullptr) == std::nullopt);
    CHECK(sp::SeatFromEnv("") == std::nullopt);
    CHECK(sp::SeatFromEnv("2") == std::nullopt);
    CHECK(sp::SeatFromEnv("01") == std::nullopt);
    CHECK(sp::SeatFromEnv("0") == 0);
    CHECK(sp::SeatFromEnv("1") == 1);
}

TEST_CASE("seat probe: no host, no call") {
    sp::Probe p(0);
    std::string say;
    CHECK(p.Step(sp::Frame{}, &say) == sp::Do::nothing);
    CHECK(say.empty());
}

TEST_CASE("seat probe: held in the seat while the host walks, a restraint verb, got off = PASS") {
    sp::Probe p(0);
    const std::string last = RunHeld(p, 0.0f, 45, true);
    CHECK(p.Passed());
    CHECK(last.find("RESULT seat 0: PASS") != std::string::npos);
    CHECK(last.find("got off after") != std::string::npos);
}

TEST_CASE("seat probe: a gap over 2 cm fails") {
    sp::Probe p(1);
    const std::string last = RunHeld(p, 0.05f, 45, true);
    CHECK_FALSE(p.Passed());
    CHECK(last.find("RESULT seat 1: FAIL") != std::string::npos);
    CHECK(p.GapMax() > sp::kGapPassM);
}

TEST_CASE("seat probe: riding in a non-restraint verb fails (the P0b verb-45 step)") {
    sp::Probe p(0);
    const std::string last = RunHeld(p, 0.0f, 40, true);
    CHECK_FALSE(p.Passed());
    CHECK(last.find("NOT restraint") != std::string::npos);
}

TEST_CASE("seat probe: still riding after the get-off frames is named") {
    sp::Probe p(0);
    const std::string last = RunHeld(p, 0.0f, 45, false);
    CHECK(last.find("FAIL get-off") != std::string::npos);
}

TEST_CASE("seat probe: the ride never takes (rider back at idle each time): FAIL after the tries, then unbind") {
    sp::Probe p(0);
    std::string say;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    int rides = 0;
    sp::Do d = sp::Do::nothing;
    for (int i = 0; i < 20 && p.Now() != sp::Probe::Stage::done; ++i) {
        d = p.Step(Idle(), &say);
        if (d == sp::Do::ride) ++rides;
    }
    CHECK(rides == sp::kRideTries);
    CHECK(d == sp::Do::unbind);
    CHECK(say.find("FAIL rider holds nothing") != std::string::npos);
}

TEST_CASE("seat probe: a host that never moved is not a PASS") {
    sp::Probe p(0);
    std::string say, last;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK(p.Step(sp::Frame{}, &say) == sp::Do::ride);
    for (int i = 0; i < sp::kWatchFrames; ++i) p.Step(Held(0.0f), &say);
    sp::Frame off = Idle();
    for (int i = 0; i < 3 && p.Now() != sp::Probe::Stage::done; ++i) {
        say.clear();
        p.Step(off, &say);
        if (!say.empty()) last = say;
    }
    CHECK_FALSE(p.Passed());
    CHECK(last.find("not judged, re-run") != std::string::npos);
}

TEST_CASE("seat probe: P0 seat 0: a pending ride (state 1) is waited for with ONE call, never re-called") {
    sp::Probe p(0);
    std::string say;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK(p.Step(Idle(), &say) == sp::Do::ride);
    sp::Frame pending;
    pending.rider_state = 1;
    for (int i = 0; i < 50; ++i) CHECK(p.Step(pending, &say) == sp::Do::nothing);
    say.clear();
    p.Step(Held(0.0f), &say);
    CHECK(p.Now() == sp::Probe::Stage::held);
    CHECK(say.find("after 1 ride call(s), 51 frame(s)") != std::string::npos);
}

TEST_CASE("seat probe: P0 seat 0: pending for good: get-off asked, and the link is never unbound while not idle") {
    sp::Probe p(0);
    std::string say, last;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK(p.Step(Idle(), &say) == sp::Do::ride);
    sp::Frame pending;
    pending.rider_state = 1;
    int rides = 0, offs = 0, unbinds = 0;
    for (int i = 0; i < sp::kMountFrames + sp::kIdleWaitFrames + 10; ++i) {
        say.clear();
        const sp::Do d = p.Step(pending, &say);
        rides += d == sp::Do::ride;
        offs += d == sp::Do::get_off;
        unbinds += d == sp::Do::unbind;
        if (!say.empty()) last = say;
    }
    CHECK(rides == 0);
    CHECK(offs == 1);
    CHECK(unbinds == 0);
    CHECK(p.Now() == sp::Probe::Stage::done);
    CHECK(last.find("stayed pending") != std::string::npos);
    CHECK(last.find("link left bound") != std::string::npos);
}

TEST_CASE("seat probe: pending, then idle after the get-off: unbound only then") {
    sp::Probe p(1);
    std::string say;
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK(p.Step(Idle(), &say) == sp::Do::ride);
    sp::Frame pending;
    pending.rider_state = 1;
    sp::Do d = sp::Do::nothing;
    for (int i = 0; i < sp::kMountFrames && d != sp::Do::get_off; ++i) d = p.Step(pending, &say);
    CHECK(d == sp::Do::get_off);
    CHECK(p.Step(pending, &say) == sp::Do::nothing);
    CHECK(p.Step(Idle(), &say) == sp::Do::unbind);
    CHECK(say.find("rider idle after") != std::string::npos);
}

TEST_CASE("seat probe decider: Holding() covers pending, riding, getting off and waiting for idle, not before or after") {
    sp::Probe p(0);
    std::string say;
    CHECK_FALSE(p.Holding());
    CHECK(p.Step(Found(), &say) == sp::Do::bind);
    CHECK_FALSE(p.Holding());
    CHECK(p.Step(Idle(), &say) == sp::Do::ride);
    CHECK(p.Holding());  // pending
    for (int i = 0; i < sp::kWatchFrames; ++i) p.Step(Held(0.01f * i), &say);
    CHECK(p.Holding());  // getting off
    sp::Frame off = Idle();
    for (int i = 0; i < 5 && p.Now() != sp::Probe::Stage::done; ++i) p.Step(off, &say);
    CHECK(p.Now() == sp::Probe::Stage::done);
    CHECK_FALSE(p.Holding());
}
