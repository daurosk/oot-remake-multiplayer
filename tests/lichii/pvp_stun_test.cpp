// Tests for a Deku Nut's stun of our Link (lichii/hook/coop_pvp_stun.h, design-pvp-nut-stun phase 1). The round is
// timed on the steady clock: these step TIME (ms), at different frame rates, never frames.
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>

#include "coop_pvp_stun.h"

using namespace CoopPvpStun;

namespace {

constexpr std::int32_t kWalk = 1;
constexpr std::int32_t kFall = 33;
constexpr std::int32_t kLand = 32;
constexpr std::int32_t kSmallHit = 134;
constexpr std::int32_t kPreEvent = 159;

// One frame: the game's own ground ask on our slot (the scheduler's Walk / Wait), then our caller (Frame + Answer).
struct Run {
    Round r;
    std::uint64_t now = 1'000'000;
    int asks = 0;
    int waits = 0;
    std::optional<std::int32_t> Step(std::uint64_t ms, std::uint64_t answer = kAnswerTaken, bool game_ground = true) {
        now += ms;
        if (game_ground) {
            r.OnGame(kWalk, true, true, now);
        }
        const auto v = r.Frame(now);
        if (v) {
            (*v == kWait ? waits : asks) += 1;
            r.Answer(*v, answer, now);
        }
        return v;
    }
};

}  // namespace

TEST_CASE("pvp stun: the round asks Paralyze, answer 3 is asked again next frame, then held with nothing asked") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    CHECK(run.r.On());
    CHECK(run.Step(16, kAnswerBusy) == kParalyze);  // the slot took a request this frame
    CHECK_FALSE(run.r.Held());
    CHECK(run.Step(16, kAnswerTaken) == kParalyze);  // asked again
    CHECK(run.r.Held());
    for (int i = 0; i < 20; ++i) {
        CHECK_FALSE(run.Step(16, kAnswerTaken, false));  // held: nothing asked
    }
    CHECK(run.r.counts().busy == 1);
    CHECK(run.r.counts().taken == 1);
}

TEST_CASE("pvp stun: the game's own requests on our slot are skipped, other slots and no round are left alone") {
    Round r;
    CHECK(r.OnGame(kWalk, true, true, 0) == Gate::leave);  // no round
    REQUIRE(r.Start(0, 2, 1));
    CHECK(r.OnGame(kWalk, true, true, 10) == Gate::skip);
    CHECK(r.OnGame(112, true, false, 10) == Gate::skip);   // an attack
    CHECK(r.OnGame(kWalk, false, true, 10) == Gate::leave);  // another slot: its own record
}

TEST_CASE("pvp stun: it ends at kStunMs with one Wait, the same at 30 and 60 frames a second") {
    for (const std::uint64_t frame_ms : {33u, 16u}) {
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13));
        const std::uint64_t start = run.now;
        std::uint64_t ended_at = 0;
        while (run.now < start + kStunMs + 200) {
            const auto v = run.Step(frame_ms, kAnswerTaken, false);
            if (v == kWait) {
                ended_at = run.now;
            }
        }
        CHECK(run.waits == 1);
        CHECK(run.asks == 1);
        CHECK_FALSE(run.r.On());
        CHECK(ended_at >= start + kStunMs);
        CHECK(ended_at < start + kStunMs + frame_ms);
        const auto e = run.r.TakeEnded();
        REQUIRE(e);
        CHECK(e->why == End::time);
        CHECK(e->after_ms >= kStunMs);
        CHECK(e->attacker == 2);
        CHECK(e->seq == 13);
        CHECK_FALSE(run.r.TakeEnded());  // once
    }
}

TEST_CASE("pvp stun: with the game's Walk every frame, Paralyze is asked again at most once in a stun (N1)") {
    for (const std::uint64_t frame_ms : {33u, 16u, 7u}) {
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13));
        const std::uint64_t start = run.now;
        while (run.now < start + kStunMs + 200) {
            run.Step(frame_ms);
        }
        CHECK(run.waits == 1);
        CHECK(run.asks == 2);
        CHECK(run.r.counts().reasks == 1);
    }
}

TEST_CASE("pvp stun: a world verb passes and the round goes on, Paralyze again once back on the ground") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    CHECK(run.Step(16) == kParalyze);
    CHECK(run.r.OnGame(kFall, true, false, run.now) == Gate::pass);
    CHECK(run.r.On());
    CHECK_FALSE(run.r.Held());
    CHECK_FALSE(run.Step(16, kAnswerTaken, false));  // the game's fall took the slot: nothing asked
    CHECK_FALSE(run.Step(16, kAnswerTaken, false));  // in the air
    CHECK(run.r.OnGame(kLand, true, false, run.now) == Gate::pass);
    CHECK(run.r.On());
    CHECK_FALSE(run.Step(16));         // the landing took the slot this frame; its Walk: on the ground again
    CHECK(run.Step(16) == kParalyze);  // asked again
    CHECK(run.r.Held());
}

TEST_CASE("pvp stun: a reaction verb during the hold passes and ends the round at once, with NO Wait after it") {
    for (const std::int32_t reaction : {134, 135, 136, kPreEvent}) {
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13));
        CHECK(run.Step(16) == kParalyze);
        CHECK(run.r.OnGame(reaction, true, false, run.now + 5) == Gate::pass);
        CHECK_FALSE(run.r.On());
        const auto e = run.r.TakeEnded();
        REQUIRE(e);
        CHECK(e->why == End::verb);
        CHECK(e->verb == reaction);  // the end line names the verb that ended it (review builder point)
        for (int i = 0; i < 200; ++i) {
            CHECK_FALSE(run.Step(16));  // no Wait, no Paralyze: the struck player is free
        }
        CHECK(run.waits == 0);
    }
}

TEST_CASE("pvp stun: Paralyze itself passes without ending the round") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    CHECK(run.r.OnGame(kParalyze, true, false, run.now) == Gate::pass);
    CHECK(run.r.On());
    CHECK_FALSE(run.r.TakeEnded());
}

TEST_CASE("pvp stun: the shield's button verb (Guard 142) is skipped, not passed: the stun goes on") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    CHECK(run.Step(16) == kParalyze);
    CHECK(run.r.OnGame(kGuard, true, false, run.now) == Gate::skip);
    CHECK(run.r.On());
    CHECK_FALSE(run.r.TakeEnded());
    CHECK(run.r.TakeInputNote());
    CHECK_FALSE(run.r.TakeInputNote());  // one line a round
}

TEST_CASE("pvp stun: N1: the game's Walk/Wait while held asks Paralyze again only from kReaskMs after it was taken") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    CHECK(run.Step(16) == kParalyze);  // taken at this time
    std::uint64_t waited = 0;
    while (waited + 16 < kReaskMs) {
        CHECK_FALSE(run.Step(16));  // the scheduler's every-frame Walk: skipped only
        waited += 16;
    }
    // From kReaskMs on, the game's Walk means its reaction is over: Paralyze asked again while time is left.
    std::optional<std::int32_t> v;
    for (int i = 0; i < 3 && !v; ++i) {
        v = run.Step(16);
    }
    CHECK(v == kParalyze);
    CHECK(run.r.counts().reasks == 1);
}

TEST_CASE("pvp stun: down, scene, our form and a lift (S1) end it with no Wait, PvP off ends it with one Wait") {
    for (const End why : {End::down, End::scene, End::form, End::lifted, End::pvp_off}) {
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13));
        CHECK(run.Step(16) == kParalyze);
        run.r.Stop(why, run.now);
        CHECK_FALSE(run.r.On());
        const auto e = run.r.TakeEnded();
        REQUIRE(e);
        CHECK(e->why == why);
        const auto v = run.Step(16);
        if (why == End::pvp_off) {
            CHECK(v == kWait);
        } else {
            CHECK_FALSE(v);
        }
        CHECK_FALSE(run.Step(16));
    }
}

TEST_CASE("pvp stun: the stun mercy refuses a new stun while one runs and for kStunMs after it ended") {
    Round r;
    REQUIRE(r.Start(0, 2, 1));
    CHECK(r.Refuses(100));
    CHECK_FALSE(r.Start(100, 3, 1));  // a second nut on a stunned player
    r.Frame(kStunMs);                 // ends by time at 2000
    CHECK_FALSE(r.On());
    CHECK(r.Refuses(kStunMs + kStunMs - 1));
    CHECK_FALSE(r.Start(kStunMs + 1000, 2, 2));
    CHECK_FALSE(r.Refuses(kStunMs + kStunMs));
    CHECK(r.Start(kStunMs + kStunMs, 2, 3));
}

TEST_CASE("pvp stun: Paralyze refused kMaxRefusals times in a row ends the round (never asked for ever)") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13));
    for (int i = 0; i < kMaxRefusals; ++i) {
        CHECK(run.Step(16, 2) == kParalyze);
    }
    CHECK_FALSE(run.r.On());
    const auto e = run.r.TakeEnded();
    REQUIRE(e);
    CHECK(e->why == End::refused);
    CHECK_FALSE(run.Step(16));  // no Wait: he was never held
}

// --- Phase 2: a formed victim (Mode::form) ---

TEST_CASE("pvp stun phase 2: a form round asks nothing, shuts the form's door for kStunMs, ends with no Wait") {
    for (const std::uint64_t step : {std::uint64_t{33}, std::uint64_t{16}}) {  // 30 and 60 steps a second
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13, Mode::form));
        CHECK(run.r.On());
        CHECK(run.r.FormHeld());
        CHECK(run.r.mode() == Mode::form);
        // our hidden Link's own requests are the game's (nothing skipped or passed by us)
        CHECK(run.r.OnGame(kWalk, true, true, run.now) == Gate::leave);
        CHECK(run.r.OnGame(kSmallHit, true, false, run.now) == Gate::leave);
        std::uint64_t t = 0;
        while (run.r.On()) {
            CHECK_FALSE(run.Step(step).has_value());
            t += step;
            REQUIRE(t <= kStunMs + step);
        }
        CHECK(t >= kStunMs);
        CHECK_FALSE(run.r.FormHeld());
        CHECK(run.asks == 0);
        CHECK(run.waits == 0);
        const auto e = run.r.TakeEnded();
        REQUIRE(e);
        CHECK(e->why == End::time);
        CHECK(e->mode == Mode::form);
        CHECK_FALSE(run.Step(step).has_value());  // no Wait after it either
    }
}

TEST_CASE("pvp stun phase 2: a strike on the held form ends it (its flinch), the mercy then refuses a new stun") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13, Mode::form));
    run.Step(500);
    CHECK(run.r.Struck(run.now));
    CHECK_FALSE(run.r.On());
    CHECK_FALSE(run.r.FormHeld());
    const auto e = run.r.TakeEnded();
    REQUIRE(e);
    CHECK(e->why == End::struck);
    CHECK_FALSE(run.r.Struck(run.now));  // none on
    CHECK_FALSE(run.r.Start(run.now + 100, 2, 14, Mode::form));
    CHECK(run.r.Start(run.now + kStunMs, 2, 15, Mode::form));
    // a Link round is never ended by Struck (a reaction verb ends it at the wrap)
    Round link;
    REQUIRE(link.Start(0, 2, 1));
    CHECK_FALSE(link.Struck(10));
    CHECK(link.On());
}

TEST_CASE("pvp stun phase 2: the form going off turns it into a Link round for the time left (no way out by a swap)") {
    Run run;
    const std::uint64_t start = run.now + 16;
    REQUIRE(run.r.Start(start, 2, 13, Mode::form));
    run.now = start;
    CHECK_FALSE(run.Step(16).has_value());
    run.Step(700 - 16);
    run.r.FormGone();
    CHECK(run.r.On());
    CHECK_FALSE(run.r.FormHeld());
    CHECK(run.r.mode() == Mode::link);
    CHECK(run.r.counts().form_gone == 1);
    const auto v = run.Step(16);
    REQUIRE(v);
    CHECK(*v == kParalyze);  // held as Link now
    while (run.r.On()) {
        run.Step(16);
    }
    const auto e = run.r.TakeEnded();
    REQUIRE(e);
    CHECK(e->why == End::time);
    CHECK(e->after_ms >= kStunMs);
    CHECK(e->after_ms < kStunMs + 32);  // the round's own time, not restarted
    CHECK(run.waits == 1);
    run.r.FormGone();  // nothing on: nothing changes
    CHECK_FALSE(run.r.On());
}

TEST_CASE("pvp stun phase 2: PvP off, down, scene and a lift end a form round with no Wait") {
    for (const End why : {End::pvp_off, End::down, End::scene, End::lifted}) {
        Run run;
        REQUIRE(run.r.Start(run.now, 2, 13, Mode::form));
        run.Step(100);
        run.r.Stop(why, run.now);
        CHECK_FALSE(run.r.On());
        CHECK_FALSE(run.r.FormHeld());
        CHECK_FALSE(run.Step(16).has_value());
        CHECK(run.waits == 0);
    }
}

TEST_CASE("pvp stun phase 2: the stunned form's pad keeps only the camera stick, ZL and the pause buttons") {
    namespace pad = CoopEnemyFormsGame::pad;
    const std::uint64_t all = pad::b | pad::y | pad::a | pad::r | pad::zl | pad::plus | pad::minus | pad::down |
                              pad::stick_l_dirs | pad::stick_r_dirs;
    CHECK(pad::StunnedInForm(all) == (pad::zl | pad::plus | pad::minus | pad::stick_r_dirs));
    CHECK(pad::StunnedInForm(pad::b | pad::y | pad::a | pad::r | pad::stick_l_dirs) == 0);
    // design-form-move P1: the left stick steers the form through its Driver (not Link): the pad bits a stunned form
    // keeps are those an unstunned one gives the game; the stun zeroes the Driver's stick in OnPad
    CHECK(pad::StunnedInForm(all) == pad::LinkInForm(all));
}

// --- Phase 4: the boomerang's stun after its hit (after_hit) ---

TEST_CASE("pvp stun phase 4: after a hit, the hit's flinch passes once within 400 ms, Paralyze again on the ground") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13, Mode::link, true));
    REQUIRE(run.Step(16) == kParalyze);
    // the hit's own flinch at 100 ms: passes, the round goes on
    run.now += 84;
    CHECK(run.r.OnGame(kSmallHit, true, false, run.now) == Gate::pass);
    CHECK(run.r.On());
    CHECK(run.r.counts().free_reactions == 1);
    CHECK_FALSE(run.r.Frame(run.now).has_value());  // the slot is the flinch's this frame
    CHECK_FALSE(run.Step(16, kAnswerTaken, false).has_value());  // in the flinch: nothing asked
    const auto again = run.Step(16);  // the game's Walk / Wait: back on the ground
    REQUIRE(again);  // (the ground ask is skipped, then Paralyze is asked)
    CHECK(*again == kParalyze);
    // a second reaction (still inside 400 ms) ends it, with no Wait
    run.now += 16;
    CHECK(run.r.OnGame(kSmallHit, true, false, run.now) == Gate::pass);
    CHECK_FALSE(run.r.On());
    const auto e = run.r.TakeEnded();
    REQUIRE(e);
    CHECK(e->why == End::verb);
    CHECK_FALSE(run.Step(16).has_value());
}

TEST_CASE("pvp stun phase 4: a reaction after 400 ms ends an after-hit round, a nut round is unchanged") {
    Run run;
    REQUIRE(run.r.Start(run.now, 2, 13, Mode::link, true));
    run.Step(16);
    run.Step(400);
    CHECK(run.r.OnGame(kSmallHit, true, false, run.now) == Gate::pass);
    CHECK_FALSE(run.r.On());
    CHECK(run.r.counts().free_reactions == 0);
    Run nut;
    REQUIRE(nut.r.Start(nut.now, 2, 14));
    nut.Step(16);
    nut.now += 50;
    CHECK(nut.r.OnGame(kSmallHit, true, false, nut.now) == Gate::pass);
    CHECK_FALSE(nut.r.On());  // a nut's round ends on the first reaction, as in phase 1
    // s2: a boomerang on an already stunned player: Start refused (its flinch then ends the running round)
    Round r;
    REQUIRE(r.Start(0, 2, 1));
    CHECK_FALSE(r.Start(100, 3, 2, Mode::link, true));
    CHECK(kPvpHitWaitMs == 400);
}
