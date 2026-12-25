// Tests for design-form-buttons-0143 phase 2's rules between the enemy forms and the revive (lichii/hook/coop_pad_claims.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>

#include "coop_enemy_forms_ui.h"
#include "coop_pad_claims.h"
#include "coop_rogue_pick.h"

using namespace CoopPadClaims;

TEST_CASE("pad claims R3: the forms button is not armed while the revive hold counts") {
    CHECK(OpenerArmed(true, false));
    CHECK_FALSE(OpenerArmed(true, true));
    CHECK_FALSE(OpenerArmed(false, false));
    CHECK_FALSE(OpenerArmed(false, true));
}

TEST_CASE("pad claims R4: a form is frozen by a stun or a revive hold, one no-input path") {
    CHECK_FALSE(FormFrozen(false, false));
    CHECK(FormFrozen(true, false));
    CHECK(FormFrozen(false, true));
    CHECK(FormFrozen(true, true));
}

TEST_CASE("pad claims R5a: B counts for the revive only while the strip is closed") {
    CHECK(ReviveButton(true, false));
    CHECK_FALSE(ReviveButton(true, true));
    CHECK_FALSE(ReviveButton(false, false));
    CHECK_FALSE(ReviveButton(false, true));
}

TEST_CASE("pad claims R5a: the B that closed the strip stays the strip's until let go (no ring on the next read)") {
    ReviveGate g;
    CHECK(g.Step(true, false));         // (strip closed: B is the revive's)
    CHECK_FALSE(g.Step(false, false));
    CHECK_FALSE(g.Step(true, true));    // B pressed with the strip open: its cancel
    CHECK_FALSE(g.Step(true, false));   // the strip closed, B still held: not a revive
    CHECK_FALSE(g.Step(true, false));
    CHECK_FALSE(g.Step(false, false));  // let go
    CHECK(g.Step(true, false));         // a new press beside the downed teammate revives
    CHECK_FALSE(g.Step(true, true));    // a revive B held when the strip shows: the strip's from then on
    CHECK_FALSE(g.Step(true, false));
}

TEST_CASE("pad claims: a claim holds while refreshed, reads false kFreshMs after its last set") {
    Claim c;
    CHECK_FALSE(c.On(0));
    c.Set(true, 1000);
    CHECK(c.On(1000));
    CHECK(c.On(1000 + kFreshMs - 1));
    CHECK_FALSE(c.On(1000 + kFreshMs));  // (the frame stopped: co-op ended, nothing set it again)
    c.Set(true, 2000);
    c.Set(false, 2016);
    CHECK_FALSE(c.On(2016));
    // (one read late across threads: the claim set this frame is seen by the next pad read; accepted, design 7.)
    SetReviveHeld(true);
    CHECK(ReviveHeld());
    SetReviveHeld(false);
    CHECK_FALSE(ReviveHeld());
    SetStripOpen(true);
    CHECK(StripOpen());
    SetStripOpen(false);
    CHECK_FALSE(StripOpen());
}

// fix-trial-swap-opens-picks-0152: a power pick and the swap strip on one pad, in the hook's order (the pick's OnPad,
// the claim, the strip).
namespace {

namespace sui = CoopEnemyFormsUi;
namespace pk = CoopRoguePick;

struct OnePad {
    pk::Picker pick;
    sui::Strip strip;
    std::optional<pk::Chosen> chosen;
    std::uint64_t now = 1000;
    bool guard = true;   // the rule under test (false: as before it)

    sui::Strip::Out Read(std::uint64_t buttons) {
        now += 10;
        std::int32_t stick[4] = {};
        buttons = pick.OnPad(buttons, stick, now, chosen);
        sui::StripPad p;
        p.opener = (buttons & sui::pad::stick_l) != 0;
        p.select = (buttons & sui::pad::a) != 0;
        p.cancel = (buttons & sui::pad::b) != 0;
        // (as Link, the last form's slot 1 under the cursor)
        return strip.Step(p, now, CoopPadClaims::StripArmed(true, guard && pick.Open()), 2, false, 0, 1);
    }
    // The levels' frame: the strip up holds the picks (CoopRogueLevels Step's `held`).
    void Frame(bool strip_seen) { pick.Step(now, true, strip_seen); }
    void Queue() { pick.Queue({2, {{1, 10}, {2, 30}, {3, 20}}, {"One", "Two", "Three"}, {}}); }
    void OpenStrip() {
        Read(sui::pad::stick_l);
        now += sui::Strip::kOpenMs;
        REQUIRE(Read(sui::pad::stick_l).opened);
    }
};

}  // namespace

TEST_CASE("fix-trial-swap-opens-picks-0152: a pick that opens in the read the strip did changes no form") {
    for (const bool guard : {false, true}) {
        OnePad g;
        g.guard = guard;
        g.OpenStrip();
        g.Queue();
        g.Frame(false);   // (the frame had read the strip as shut)
        REQUIRE(g.pick.Open());
        const auto o = g.Read(sui::pad::stick_l);   // (still held in: the pick holds the pad)
        CHECK(o.closed);
        CHECK(o.pick.has_value() == !guard);
        CHECK_FALSE(g.chosen.has_value());
    }
}

TEST_CASE("fix-trial-swap-opens-picks-0152: a pick that comes while the strip is up waits, and the strip's A takes no power") {
    OnePad g;
    g.OpenStrip();
    g.Queue();
    g.Frame(g.strip.Open());
    CHECK_FALSE(g.pick.Open());
    const auto o = g.Read(sui::pad::stick_l | sui::pad::a);   // (the strip's own A: the form)
    CHECK(o.pick == std::optional<std::size_t>{1});
    g.Frame(g.strip.Open());
    REQUIRE(g.pick.Open());
    g.Read(sui::pad::stick_l | sui::pad::a);
    g.now += pk::kGuardMs + 100;
    g.Read(sui::pad::stick_l | sui::pad::a);   // (the same A held past the guard)
    CHECK_FALSE(g.chosen.has_value());
}

TEST_CASE("fix-trial-swap-opens-picks-0152: a stick held in over a pick, its reroll, its take or skip opens no strip") {
    for (const std::uint64_t end : {pk::kPadA, pk::kPadB}) {
        OnePad g;
        g.Queue();
        g.Frame(false);
        REQUIRE(g.pick.Open());
        g.Read(sui::pad::stick_l);
        g.now += pk::kGuardMs + sui::Strip::kOpenMs;
        CHECK_FALSE(g.Read(sui::pad::stick_l).open);
        g.Read(sui::pad::stick_l | pk::kPadX);
        CHECK(g.pick.TakeReroll().has_value());
        CHECK_FALSE(g.Read(sui::pad::stick_l | end).open);
        REQUIRE(g.chosen.has_value());
        CHECK(g.chosen->skipped == (end == pk::kPadB));
        g.now += sui::Strip::kOpenMs + 100;
        const auto o = g.Read(sui::pad::stick_l);   // (the same hold after the page: never the strip's)
        CHECK_FALSE(o.open);
        CHECK_FALSE(o.pick.has_value());
        g.Read(0);
        g.OpenStrip();   // (a new hold: the strip as always)
    }
}

TEST_CASE("pad claims: the card's claim") {
    CoopPadClaims::SetCardOpen(true);
    CHECK(CoopPadClaims::CardOpen());
    CoopPadClaims::SetCardOpen(false);
    CHECK_FALSE(CoopPadClaims::CardOpen());
    CHECK(CoopPadClaims::StripArmed(true, false));
    CHECK_FALSE(CoopPadClaims::StripArmed(true, true));
    CHECK_FALSE(CoopPadClaims::StripArmed(false, false));
}
