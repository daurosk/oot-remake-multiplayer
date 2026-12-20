// Tests for the enemy forms strip's pure part (lichii/hook/coop_enemy_forms_ui.cpp, row 342 phase 2).
#include <doctest/doctest.h>

#include <array>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_enemy_forms_ui.h"

using namespace CoopEnemyFormsUi;

namespace {

const std::vector<Entry> kKinds{{"Enemy_Stalchild", "CoopForm_Stalchild"},
                                {"Enemy_Moblin", "CoopForm_Moblin"},
                                {"Enemy_Stalfos", "CoopForm_Stalfos"}};

// forms-gate-342's unlock, as a stub: the kinds killed on this save.
UnlockedFn Killed(std::set<std::string> kinds) {
    return [kinds = std::move(kinds)](std::string_view enemy) { return kinds.count(std::string(enemy)) != 0; };
}

// The forms button (design-ootrr-buttons, owner 12-04): the left stick held in.
StripPad Hold() {
    StripPad p;
    p.opener = true;
    return p;
}

// Whether the game gets the left stick press this read.
bool StickToGame(const Strip::Out& o) {
    return (o.eat_mask & pad::stick_l) == 0;
}

}  // namespace

TEST_CASE("the strip lists Link first, then each kind both in the pack and unlocked, in the table's order") {
    const std::set<std::string> pack{"CoopForm_Stalchild", "CoopForm_Moblin", "CoopForm_Stalfos"};
    const auto all = StripEntries(kKinds, pack, Killed({"Enemy_Stalfos", "Enemy_Stalchild", "Enemy_Moblin"}));
    REQUIRE(all.size() == 4);
    CHECK(all[0].IsLink());
    CHECK(all[1].enemy == "Enemy_Stalchild");
    CHECK(all[2].enemy == "Enemy_Moblin");
    CHECK(all[3].enemy == "Enemy_Stalfos");

    SUBCASE("a kind the player has not killed is not listed") {
        const auto some = StripEntries(kKinds, pack, Killed({"Enemy_Stalfos"}));
        REQUIRE(some.size() == 2);
        CHECK(some[1].actor == "CoopForm_Stalfos");
    }
    SUBCASE("a kind the pack has no actor for (an old pack, a kind that failed its pack checks) is not listed") {
        const auto some = StripEntries(kKinds, {"CoopForm_Moblin"}, Killed({"Enemy_Stalchild", "Enemy_Moblin"}));
        REQUIRE(some.size() == 2);
        CHECK(some[1].enemy == "Enemy_Moblin");
    }
    SUBCASE("no unlock function, nothing unlocked or an empty pack: Link alone") {
        CHECK(StripEntries(kKinds, pack, nullptr).size() == 1);
        CHECK(StripEntries(kKinds, pack, Killed({})).size() == 1);
        CHECK(StripEntries(kKinds, {}, Killed({"Enemy_Stalchild"})).size() == 1);
        CHECK(StripEntries({}, pack, Killed({"Enemy_Stalchild"})).size() == 1);
    }
    SUBCASE("a Link row or a kind twice in the table is listed once, Link stays first") {
        std::vector<Entry> kinds{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"},
                                 {"Enemy_Stalchild", "CoopForm_Stalchild"}};
        const auto e = StripEntries(kinds, pack, Killed({"Enemy_Stalchild"}));
        REQUIRE(e.size() == 2);
        CHECK(e[0].IsLink());
    }
    SUBCASE("each kind's name is the game's own message label, Link has none") {
        CHECK(NameLabel(all[1]) == "Enemy_Stalchild_Name");
        CHECK(NameLabel(all[3]) == "Enemy_Stalfos_Name");
        CHECK(NameLabel(all[0]).empty());
    }
    SUBCASE("IndexOf: the player's slot, Link for none or a kind not listed") {
        CHECK(IndexOf(all, "") == 0);
        CHECK(IndexOf(all, "Enemy_Moblin") == 2);
        CHECK(IndexOf(all, "Enemy_Wolfos") == 0);
    }
}

TEST_CASE("plain Link: a tap of the left stick does nothing, a hold opens the strip on Link, the press is ours meanwhile") {
    Strip s;
    // A tap: kept from the game while armed (no game action reads it in free play, design-ootrr-buttons B0); no pick,
    // nothing for the game after the let go.
    auto o = s.Step(Hold(), 0, true, 3, false, 0);
    CHECK_FALSE(StickToGame(o));
    CHECK_FALSE(o.open);
    o = s.Step({}, 100, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.closed);
    CHECK(o.eat_mask == 0);
    CHECK(s.Step({}, 400, true, 3, false, 0).eat_mask == 0);

    // A hold: never the game's, the strip's from kOpenMs.
    o = s.Step(Hold(), 1000, true, 3, false, 0);
    CHECK_FALSE(StickToGame(o));
    o = s.Step(Hold(), 1000 + Strip::kOpenMs - 1, true, 3, false, 0);
    CHECK_FALSE(StickToGame(o));
    CHECK_FALSE(o.open);
    o = s.Step(Hold(), 1000 + Strip::kOpenMs, true, 3, false, 0);
    CHECK(o.opened);
    CHECK(o.open);
    CHECK(o.eat);
    CHECK(o.cursor == 0);
    CHECK_FALSE(StickToGame(o));
    // Let go on Link: closed, no pick (Link is what the player is).
    o = s.Step({}, 1700, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.open);
    CHECK_FALSE(o.eat);
    CHECK(o.eat_mask == 0);
}

TEST_CASE("design-ootrr-buttons: as plain Link the D-pad is the game's and OOTRR's, D-pad Down / Up holds never open") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    // OOTRR's quick gear: a held D-pad Down (other boots) or Up (next mask) reaches the game from the first read.
    StripPad p;
    p.down = true;
    for (std::uint64_t t = 0; t < 2000; t += 16) {
        const auto o = s.Step(p, t, true, 4, false, 0);
        CHECK((o.eat_mask & kDpad) == 0);
        CHECK_FALSE(o.open);
        CHECK_FALSE(o.pick);
    }
    p.opener = false;
    p.up = true;
    for (std::uint64_t t = 2000; t < 4000; t += 16) {
        const auto o = s.Step(p, t, true, 4, false, 0);
        CHECK((o.eat_mask & kDpad) == 0);
        CHECK_FALSE(o.open);
    }
    // In a form too, a D-pad hold alone never opens (the glue keeps the D-pad from Link there, R2).
    StripPad d;
    d.down = true;
    s.Step(d, 4100, true, 4, true, 2);
    CHECK_FALSE(s.Step(d, 4100 + 2 * Strip::kOpenMs, true, 4, true, 2).open);
    CHECK_FALSE(s.Step({}, 4100 + 2 * Strip::kOpenMs + 16, true, 4, true, 2).pick);
    // With the stick held in (it may still become the strip's) the D-pad stays the game's until the strip opens.
    p = Hold();
    p.right = true;
    auto o = s.Step(p, 5000, true, 4, false, 0);
    CHECK((o.eat_mask & kDpad) == 0);
    CHECK((o.eat_mask & stick_l) != 0);
    o = s.Step(p, 5000 + Strip::kOpenMs, true, 4, false, 0);
    REQUIRE(o.open);
    CHECK((o.eat_mask & pad::EatenWhileOpen(pad::stick_l)) == pad::EatenWhileOpen(pad::stick_l));
    // The stick let go with D-pad Down held (the open strip had it): Down stays kept until let go, never a new press
    // for the game's boots toggle under the strip.
    p = Hold();
    p.down = true;
    s.Step(p, 5000 + Strip::kOpenMs + 16, true, 4, false, 0);
    p.opener = false;
    o = s.Step(p, 5000 + Strip::kOpenMs + 32, true, 4, false, 0);
    CHECK(o.closed);
    CHECK((o.eat_mask & down) != 0);
    CHECK(s.Step({}, 5000 + Strip::kOpenMs + 48, true, 4, false, 0).eat_mask == 0);
    // A new press of D-pad Down is the game's again.
    CHECK(s.Step(d, 5000 + Strip::kOpenMs + 64, true, 4, false, 0).eat_mask == 0);
}

TEST_CASE("forms-strip-fix: no D-pad press reaches the game under the open strip or after it closes") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    s.Step(Hold(), 0, true, 4, false, 0);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 4, false, 0);
    REQUIRE(o.open);
    CHECK((o.eat_mask & pad::EatenWhileOpen(pad::stick_l)) == pad::EatenWhileOpen(pad::stick_l));
    // D-pad Right steps to the Stalchild; the stick let go with Right still held: the pick, and Right stays kept
    // from the game until it is let go (no new press for the game: Navi's talk).
    auto p = Hold();
    p.right = true;
    o = s.Step(p, Strip::kOpenMs + 16, true, 4, false, 0);
    CHECK(o.cursor == 1);
    p.opener = false;
    o = s.Step(p, Strip::kOpenMs + 32, true, 4, false, 0);
    REQUIRE(o.pick);
    CHECK(*o.pick == 1);
    CHECK((o.eat_mask & right) != 0);
    for (std::uint64_t t = Strip::kOpenMs + 48; t < Strip::kOpenMs + 2000; t += 16) {
        o = s.Step(p, t, true, 4, false, 0);
        CHECK((o.eat_mask & right) != 0);
        CHECK(StickToGame(o));  // (the stick is let go: nothing of it is kept)
    }
    o = s.Step({}, Strip::kOpenMs + 2016, true, 4, false, 0);
    CHECK(o.eat_mask == 0);
    // A new press of Right is the game's again.
    StripPad r;
    r.right = true;
    CHECK(s.Step(r, Strip::kOpenMs + 2032, true, 4, false, 0).eat_mask == 0);
}

TEST_CASE("forms-strip-fix: a B held through a closed strip stays kept until let go") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0).open);
    auto p = Hold();
    p.cancel = true;
    auto o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    REQUIRE(o.closed);
    p.opener = false;   // (the stick let go, B still held: no sword swing for the game)
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK((o.eat_mask & b) != 0);
    CHECK_FALSE(o.pick);
    CHECK(s.Step({}, Strip::kOpenMs + 48, true, 3, false, 0).eat_mask == 0);
}

TEST_CASE("open: D-pad Right / Left and the stick move the cursor, stopping at the ends, letting go takes it") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0).open);
    std::uint64_t t = Strip::kOpenMs;

    auto p = Hold();
    p.right = true;
    auto o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 1);
    // Held: no step again before kRepeatFirstMs, then one every kRepeatMs; it stops at the last slot.
    o = s.Step(p, t + Strip::kRepeatFirstMs - 1, true, 3, false, 0);
    CHECK_FALSE(o.moved);
    o = s.Step(p, t + Strip::kRepeatFirstMs, true, 3, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 2);
    o = s.Step(p, t + Strip::kRepeatFirstMs + Strip::kRepeatMs, true, 3, false, 0);
    CHECK_FALSE(o.moved);
    CHECK(o.cursor == 2);
    t += Strip::kRepeatFirstMs + Strip::kRepeatMs;

    // The stick: one step per push past kStickOn, again only after it came back under kStickOff.
    p = Hold();
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    p.stick_x = -0.4f;  // between the two: still out
    s.Step(p, t += 16, true, 3, false, 0);
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    p.stick_x = 0;
    s.Step(p, t += 16, true, 3, false, 0);
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 0);
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 0);  // (the first slot: it stops)
    p.stick_x = 0;
    s.Step(p, t += 16, true, 3, false, 0);
    p.left = false;
    p.right = true;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);

    o = s.Step({}, t += 16, true, 3, false, 0);
    CHECK(o.closed);
    REQUIRE(o.pick);
    CHECK(*o.pick == 1);
}

TEST_CASE("open: what is held when it opens does not step, B closes it with no pick and keeps the hold") {
    Strip s;
    auto p = Hold();
    p.right = true;
    p.stick_x = 1.0f;
    s.Step(p, 0, true, 3, false, 0);
    auto o = s.Step(p, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    CHECK(o.cursor == 0);
    o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.cursor == 0);

    p = Hold();
    p.cancel = true;
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    CHECK(o.eat);  // (the rest of this hold, B too, is not the game's)
    CHECK_FALSE(StickToGame(o));
    o = s.Step(Hold(), Strip::kOpenMs + 2000, true, 3, false, 0);
    CHECK_FALSE(o.open);  // (not again in the same hold)
    CHECK_FALSE(StickToGame(o));
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.closed);
    // The next press counts again (kept from the game, it may be the strip's); a tap leaves nothing after.
    CHECK_FALSE(StickToGame(s.Step(Hold(), Strip::kOpenMs + 3000, true, 3, false, 0)));
    CHECK(s.Step({}, Strip::kOpenMs + 3100, true, 3, false, 0).eat_mask == 0);
    s.Step(Hold(), Strip::kOpenMs + 4000, true, 3, false, 0);
    CHECK(s.Step(Hold(), Strip::kOpenMs + 4000 + Strip::kOpenMs, true, 3, false, 0).open);
}

TEST_CASE("in a form: a tap does nothing, a hold opens on Link, a let go or A there is back to Link") {
    Strip s;
    auto o = s.Step(Hold(), 0, true, 3, true, 2);
    CHECK_FALSE(StickToGame(o));
    o = s.Step({}, 200, true, 3, true, 2);
    CHECK_FALSE(o.pick);  // (design-ootrr-buttons Q2 (a): no tap action)
    s.Step(Hold(), 1000, true, 3, true, 2);
    o = s.Step(Hold(), 1000 + Strip::kOpenMs, true, 3, true, 2);
    REQUIRE(o.open);
    CHECK(o.cursor == 0);  // (on Link)
    o = s.Step({}, 1600, true, 3, true, 2);
    CHECK(o.closed);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
    // Hold, then A: Link too.
    s.Step(Hold(), 3000, true, 3, true, 2);
    REQUIRE(s.Step(Hold(), 3000 + Strip::kOpenMs, true, 3, true, 2).open);
    auto a = Hold();
    a.select = true;
    o = s.Step(a, 3000 + Strip::kOpenMs + 16, true, 3, true, 2);
    CHECK(std::string(o.closed_by) == "A");
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
}

TEST_CASE("nothing to take: plain Link's hold never opens, a form with nothing else turns back on the hold") {
    Strip s;
    s.Step(Hold(), 0, true, 1, false, 0);
    auto o = s.Step(Hold(), Strip::kOpenMs + 100, true, 1, false, 0);
    CHECK_FALSE(o.open);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(s.Step({}, 900, true, 1, false, 0).pick);
    // (a form on while the strip has only Link: its unlock went away)
    s.Step(Hold(), 2000, true, 1, true, 1);
    o = s.Step(Hold(), 2000 + Strip::kOpenMs, true, 1, true, 1);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
    CHECK(o.eat);
    CHECK_FALSE(s.Step({}, 2700, true, 1, false, 0).pick);  // (no second pick on the let go)
}

TEST_CASE("not armed: the press as it comes, an open strip closes with no pick, an armed hold stays kept until let go") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0).open);
    auto o = s.Step(Hold(), Strip::kOpenMs + 16, false, 3, false, 0);  // (a menu or an event came)
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    CHECK_FALSE(o.pick);
    // B0: a hold that began armed stays kept from the game until let go (an event would hide its text box).
    CHECK_FALSE(StickToGame(o));
    CHECK_FALSE(StickToGame(s.Step(Hold(), Strip::kOpenMs + 500, false, 3, false, 0)));
    // Armed again with the same hold: it does not open.
    o = s.Step(Hold(), Strip::kOpenMs + 2000, true, 3, false, 0);
    CHECK_FALSE(o.open);
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    CHECK(o.eat_mask == 0);
    // Unarmed: never a pick, never open, the button is the game's.
    for (std::uint64_t t = 5000; t < 6000; t += 16) {
        o = s.Step(Hold(), t, false, 3, false, 0);
        CHECK(StickToGame(o));
        CHECK_FALSE(o.open);
    }
    // Armed under a hold that began unarmed: still the game's until let go, never an open.
    for (std::uint64_t t = 6000; t < 6000 + 2 * Strip::kOpenMs; t += 16) {
        o = s.Step(Hold(), t, true, 3, false, 0);
        CHECK(StickToGame(o));
        CHECK_FALSE(o.open);
    }
    CHECK_FALSE(s.Step({}, 7100, false, 3, false, 0).pick);
}

TEST_CASE("row 483: the game gets the stick press only when the pad has it and the strip does not keep it") {
    // (the hook used to feed a held L3 on every read with the banner up: Event.module HoldLSPush hid every text box)
    CHECK_FALSE(CoopEnemyFormsUi::StickToGame(false, 0));
    CHECK(CoopEnemyFormsUi::StickToGame(true, 0));
    CHECK_FALSE(CoopEnemyFormsUi::StickToGame(true, pad::stick_l));
    CHECK_FALSE(CoopEnemyFormsUi::StickToGame(false, pad::stick_l));
    CHECK(CoopEnemyFormsUi::StickToGame(true, pad::down));
    // An idle strip (nothing held), armed and unarmed, in a form or not: never a press for the game.
    for (const bool armed : {true, false}) {
        for (const bool in_form : {false, true}) {
            Strip s;
            for (std::uint64_t t = 0; t < 2 * Strip::kOpenMs; t += 16) {
                const auto o = s.Step({}, t, armed, 3, in_form, in_form ? 1 : 0);
                CHECK_FALSE(CoopEnemyFormsUi::StickToGame(false, o.eat_mask));
                CHECK_FALSE(o.open);
            }
        }
    }
    // A real hold, unarmed (an event or a menu): the game's own press, as it comes.
    Strip s;
    const auto o = s.Step(Hold(), 0, false, 3, false, 0);
    CHECK(CoopEnemyFormsUi::StickToGame(true, o.eat_mask));
}

TEST_CASE("R3: the right stick pressed in before the open makes the hold the game's (OOTRR's Spawn enemies chord)") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    auto p = Hold();
    p.other = true;
    auto o = s.Step(p, 200, true, 3, false, 0);
    CHECK(StickToGame(o));
    o = s.Step(p, Strip::kOpenMs, true, 3, false, 0);
    CHECK_FALSE(o.open);
    // The right stick let go, the left one still in: still the game's, still no open.
    o = s.Step(Hold(), 2 * Strip::kOpenMs, true, 3, false, 0);
    CHECK(StickToGame(o));
    CHECK_FALSE(o.open);
    CHECK_FALSE(s.Step({}, 2 * Strip::kOpenMs + 16, true, 3, false, 0).pick);
    // The next hold counts again; the right stick pressed while the strip is open changes nothing.
    s.Step(Hold(), 5000, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), 5000 + Strip::kOpenMs, true, 3, false, 0).open);
    o = s.Step(p, 5000 + Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.open);
    CHECK_FALSE(StickToGame(o));
}

// design-form-buttons-0143: the same strip for either forms button; only the opener's bit is kept, the other stick's
// press is never the strip's (R1).
TEST_CASE("design-form-buttons-0143: either opener: tap nothing, hold opens, its own bit kept, the other stick's chord") {
    for (const std::uint64_t bit : {pad::stick_l, pad::stick_r}) {
        CAPTURE(bit);
        const std::uint64_t other_bit = bit == pad::stick_l ? pad::stick_r : pad::stick_l;
        StripPad h;
        h.opener = true;
        h.opener_bit = bit;
        StripPad none;
        none.opener_bit = bit;
        Strip s;
        auto o = s.Step(h, 0, true, 3, false, 0);
        CHECK((o.eat_mask & bit) == bit);
        CHECK((o.eat_mask & other_bit) == 0);
        CHECK_FALSE(CoopEnemyFormsUi::StickToGame(true, o.eat_mask, bit));
        o = s.Step(none, 100, true, 3, false, 0);  // (a tap: nothing)
        CHECK_FALSE(o.pick);
        CHECK(o.eat_mask == 0);
        s.Step(h, 1000, true, 3, false, 0);
        o = s.Step(h, 1000 + Strip::kOpenMs, true, 3, false, 0);
        REQUIRE(o.open);
        CHECK(o.eat_mask == pad::EatenWhileOpen(bit));
        CHECK((o.eat_mask & other_bit) == 0);  // (the other press is the game's even while it is open)
        // D-pad Right moves, the let go takes
        StripPad r = h;
        r.right = true;
        CHECK(s.Step(r, 1000 + Strip::kOpenMs + 16, true, 3, false, 0).moved);
        o = s.Step(none, 1000 + Strip::kOpenMs + 32, true, 3, false, 0);
        CHECK(o.closed);
        CHECK(o.pick == std::optional<std::size_t>{1});
        // R1: the other stick in before the open: the hold is the game's, never an open
        Strip c;
        c.Step(h, 3000, true, 3, false, 0);
        StripPad both = h;
        both.other = true;
        o = c.Step(both, 3100, true, 3, false, 0);
        CHECK(CoopEnemyFormsUi::StickToGame(true, o.eat_mask, bit));
        o = c.Step(h, 3000 + 2 * Strip::kOpenMs, true, 3, false, 0);
        CHECK_FALSE(o.open);
        CHECK(CoopEnemyFormsUi::StickToGame(true, o.eat_mask, bit));
        // Not armed: the press as it comes, for either button
        Strip u;
        CHECK(CoopEnemyFormsUi::StickToGame(true, u.Step(h, 0, false, 3, false, 0).eat_mask, bit));
    }
    // (the default is the left stick: an old StripPad reads as before)
    CHECK(StripPad{}.opener_bit == pad::stick_l);
    CHECK(pad::EatenWhileOpen(pad::stick_l) == (pad::kEatenWhileOpenBase | pad::stick_l));
}

TEST_CASE("the strip shrinking while open keeps the cursor on a slot, a bad current slot is Link") {
    Strip s;
    s.Step(Hold(), 0, true, 4, true, 3);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 4, true, 3);
    REQUIRE(o.cursor == 0);  // (in a form it opens on Link)
    StripPad r = Hold();
    r.right = true;
    for (std::uint64_t t = Strip::kOpenMs + 16; t < Strip::kOpenMs + 2000; t += 16) {
        o = s.Step(r, t, true, 4, true, 3);
    }
    REQUIRE(o.cursor == 3);
    o = s.Step(Hold(), Strip::kOpenMs + 2016, true, 2, true, 1);
    CHECK(o.cursor == 1);
    o = s.Step({}, Strip::kOpenMs + 2032, true, 2, true, 1);
    CHECK_FALSE(o.pick);

    Strip t;
    t.Step(Hold(), 0, true, 2, true, 9);
    o = t.Step(Hold(), Strip::kOpenMs, true, 2, true, 9);
    CHECK(o.cursor == 0);
    // (a count of 0 is Link alone: still open, cursor 0; still in the form: a form end closes it, design-fix-496 F2)
    CHECK(t.Step(Hold(), 0, true, 0, true, 0).open);
}

TEST_CASE("a form that is not listed (its unlock went away): the strip opens on Link and letting go there is a pick") {
    Strip s;
    s.Step(Hold(), 0, true, 3, true, 0);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 3, true, 0);
    REQUIRE(o.open);
    CHECK(o.cursor == 0);
    CHECK_FALSE(StickToGame(o));
    o = s.Step({}, Strip::kOpenMs + 16, true, 3, true, 0);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
}

TEST_CASE("open: a B already held when the strip opens does not close it, a new press does (review-a105-4)") {
    Strip s;
    auto p = Hold();
    p.cancel = true;
    s.Step(p, 0, true, 3, false, 0);
    auto o = s.Step(p, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.open);
    p.cancel = false;
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK(o.open);
    p.cancel = true;
    o = s.Step(p, Strip::kOpenMs + 48, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
}

TEST_CASE("row 467: the right stick moves the strip while the left stick is held in, repeats when held, the let go takes") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    s.Step(Hold(), 0, true, 4, false, 0);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 4, false, 0);
    REQUIRE(o.opened);
    CHECK((o.eat_mask & stick_r_dirs) == stick_r_dirs);  // (the right stick is the strip's, not the camera's)
    // The right stick past kStickOn: +1 at once; held: +1 after kRepeatFirstMs, then every kRepeatMs.
    auto p = Hold();
    p.stick_rx = 0.7f;
    const std::uint64_t t0 = Strip::kOpenMs + 16;
    o = s.Step(p, t0, true, 4, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 1);
    CHECK(o.eat);
    o = s.Step(p, t0 + Strip::kRepeatFirstMs - 1, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    o = s.Step(p, t0 + Strip::kRepeatFirstMs, true, 4, false, 0);
    CHECK(o.cursor == 2);
    p.stick_rx = 0.4f;  // (between kStickOff and kStickOn: still held)
    o = s.Step(p, t0 + Strip::kRepeatFirstMs + Strip::kRepeatMs, true, 4, false, 0);
    CHECK(o.cursor == 3);
    // Back to the centre, then left: -1.
    p.stick_rx = 0;
    s.Step(p, t0 + 2000, true, 4, false, 0);
    p.stick_rx = -0.9f;
    o = s.Step(p, t0 + 2016, true, 4, false, 0);
    CHECK(o.cursor == 2);
    // The left stick held right a little less than the right stick held left: the right stick's way.
    p.stick_x = 0.6f;
    o = s.Step(p, t0 + 2032, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    CHECK(o.cursor == 2);
    // Let go of the left stick press (the right stick still out): the slot under the cursor is taken, it closes.
    p.opener = false;
    o = s.Step(p, t0 + 2048, true, 4, false, 0);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "let go");
    REQUIRE(o.pick);
    CHECK(*o.pick == 2);
    CHECK_FALSE(o.open);
    CHECK(StickToGame(o));  // (let go: nothing of the press is kept)
}

TEST_CASE("row 467: a let go with no move is no change as plain Link, in a form it opens on Link") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0).open);
    auto o = s.Step({}, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
    // In a form (slot 2): moved to the form it is with the right stick, let go: no pick.
    s.Step(Hold(), 4000, true, 3, true, 2);
    REQUIRE(s.Step(Hold(), 4000 + Strip::kOpenMs, true, 3, true, 2).open);
    auto p = Hold();
    p.stick_rx = 1.0f;
    s.Step(p, 4000 + Strip::kOpenMs + 16, true, 3, true, 2);  // -> 1
    o = s.Step(p, 4000 + Strip::kOpenMs + 16 + Strip::kRepeatFirstMs, true, 3, true, 2);  // -> 2
    CHECK(o.cursor == 2);
    p.opener = false;
    o = s.Step(p, 4000 + Strip::kOpenMs + 600, true, 3, true, 2);
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
}

TEST_CASE("the banner line: the cursor's slot in brackets with its neighbours and where it is") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    CHECK(BannerLine(e, 0) == "[ Link ]  Stalchild  1/3");
    CHECK(BannerLine(e, 1) == "Link  [ Stalchild ]  Moblin  2/3");
    CHECK(BannerLine(e, 2) == "Stalchild  [ Moblin ]  3/3");
    CHECK(BannerLine(e, 3).empty());
    CHECK(BannerLine({}, 0).empty());
    CHECK(ShownName({"Enemy_Wolfos", ""}) == "Wolfos");
}

TEST_CASE("the banner line puts each slot's word through the i18n (review-a105-4 c), the frame stays as it is") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    std::vector<std::string> asked;
    const auto word = [&](std::string_view en) {
        asked.emplace_back(en);
        return en == "Stalchild" ? std::string("Stalkind") : std::string(en);
    };
    CHECK(BannerLine(e, 1, word) == "Link  [ Stalkind ]  Moblin  2/3");
    CHECK(asked == std::vector<std::string>{"Link", "Stalchild", "Moblin"});
    CHECK(BannerLine(e, 1, nullptr) == BannerLine(e, 1));
}

TEST_CASE("unarmed with the button held (the banner went or came back mid-hold): no open, no pick, the next hold counts") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0).open);
    auto o = s.Step(Hold(), Strip::kOpenMs + 16, false, 3, false, 0);   // (the banner went)
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
    o = s.Step(Hold(), Strip::kOpenMs + 2000, true, 3, false, 0);        // (it came back, same hold)
    CHECK_FALSE(o.open);
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    s.Step(Hold(), 9000, true, 3, false, 0);
    CHECK(s.Step(Hold(), 9000 + Strip::kOpenMs, true, 3, false, 0).open);
}

TEST_CASE("form names: the pack's coop_form_names.txt lines are read, anything else is skipped") {
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\r\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n"
                                  "CoopForm_LikeLike\tUSen\tLike Two\n"
                                  "no tabs here\n"
                                  "\tUSen\tno actor\n"
                                  "CoopForm_X\t\tno code\n"
                                  "CoopForm_X\tUSen\t\n"
                                  "CoopForm_X\tUSen\ta\tb\n"
                                  "CoopForm_TorchSlug\tJPja\tUTF-8 \xe3\x82\xb9");  // (no line end at the end)
    REQUIRE(n.size() == 3);
    CHECK(n.at("CoopForm_IronKnuckle_Black").at("USen") == "Iron Fist");  // (the CR dropped)
    CHECK(n.at("CoopForm_IronKnuckle_Black").at("EUde") == "Eisenfaust");
    CHECK(n.at("CoopForm_LikeLike").size() == 1);
    CHECK(n.at("CoopForm_TorchSlug").at("JPja") == "UTF-8 \xe3\x82\xb9");
    CHECK(n.count("CoopForm_X") == 0);
    CHECK(ParseFormNames("").empty());
}

TEST_CASE("form names: the game's language code picks its Mals archive") {
    CHECK(MalsFor("en") == "USen");
    CHECK(MalsFor("en-US") == "USen");
    CHECK(MalsFor("en-GB") == "EUen");
    CHECK(MalsFor("ja") == "JPja");
    CHECK(MalsFor("FR") == "EUfr");
    CHECK(MalsFor("fr-CA") == "USfr");
    CHECK(MalsFor("fr-FR") == "EUfr");  // (its first part)
    CHECK(MalsFor("es-419") == "USes");
    CHECK(MalsFor("pt-BR") == "USpt");
    CHECK(MalsFor("ko") == "KRko");
    CHECK(MalsFor("zh-Hans") == "CNzh");
    CHECK(MalsFor("zh-Hans-CN") == "CNzh");  // (its first two parts)
    CHECK(MalsFor("zh_TW") == "TWzh");
    CHECK(MalsFor("zh-Hant") == "TWzh");
    CHECK(MalsFor("xx").empty());
    CHECK(MalsFor("").empty());
}

TEST_CASE("form names: the game's name in its language, else its English one, else none") {
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n"
                                  "CoopForm_Gibdo\tEUen\tWrapped\n");
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "de") == "Eisenfaust");
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "ja") == "Iron Fist");  // (no JPja line: USen)
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "xx") == "Iron Fist");
    CHECK(GameName(n, "CoopForm_Gibdo", "en-US") == "Wrapped");            // (no USen line: EUen)
    CHECK(GameName(n, "CoopForm_LikeLike", "en").empty());                 // (not named: the word)
    CHECK(GameName({}, "CoopForm_Gibdo", "en").empty());
}

TEST_CASE("the banner line shows each kind by the game's name, never through the i18n, unnamed ones keep their word") {
    const std::vector<Entry> e{{},
                               {"Enemy_IronKnuckle_Black", "CoopForm_IronKnuckle_Black"},
                               {"Enemy_LikeLike", "CoopForm_LikeLike"}};
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n");
    std::vector<std::string> asked;
    const auto word = [&](std::string_view en) {
        asked.emplace_back(en);
        return "~" + std::string(en);
    };
    CHECK(BannerLine(e, 1, word, n, "de") == "~Link  [ Eisenfaust ]  ~LikeLike  2/3");
    CHECK(asked == std::vector<std::string>{"Link", "LikeLike"});
    CHECK(BannerLine(e, 1, nullptr, n, "en-US") == "Link  [ Iron Fist ]  LikeLike  2/3");
    CHECK(BannerLine(e, 1, nullptr, {}, "de") == BannerLine(e, 1));  // (an older pack: as before)
}

TEST_CASE("the banner line too wide drops the left neighbour, then the right one, never the cursor's slot") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    const auto upto = [](std::size_t n) {
        return [n](std::string_view line) { return line.size() <= n; };
    };
    const std::string full = BannerLine(e, 1);
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(full.size())) == full);
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(full.size() - 1)) == "[ Stalchild ]  Moblin  2/3");
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(10)) == "[ Stalchild ]  2/3");
    CHECK(BannerLine(e, 0, nullptr, {}, "", upto(0)) == "[ Link ]  1/3");
}

TEST_CASE("P-MENU: a new press of A takes the slot under the cursor and closes, an A held at the open does not") {
    Strip s;
    StripPad held = Hold();
    held.select = true;  // (A already held when the strip opens)
    s.Step(held, 0, true, 3, false, 0);
    auto o = s.Step(held, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    CHECK((o.eat_mask & pad::a) == pad::a);   // (A is not the game's while open)
    StripPad right = Hold();
    right.right = true;
    o = s.Step(right, Strip::kOpenMs + 16, true, 3, false, 0);   // (A let go; the cursor steps to slot 1)
    CHECK(o.moved);
    CHECK(o.open);
    o = s.Step(Hold(), Strip::kOpenMs + 32, true, 3, false, 0);
    StripPad a = Hold();
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 48, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    REQUIRE(o.pick.has_value());
    CHECK(*o.pick == 1);
    CHECK(o.eat);                             // (the rest of the hold is ours)
    CHECK((o.eat_mask & pad::a) == pad::a);
    // The stick let go after: no second pick; A still held stays kept from the game until let go.
    StripPad just_a;
    just_a.select = true;
    o = s.Step(just_a, Strip::kOpenMs + 64, true, 3, false, 0);
    CHECK_FALSE(o.pick.has_value());
    CHECK((o.eat_mask & pad::a) == pad::a);
    CHECK(s.Step({}, Strip::kOpenMs + 80, true, 3, false, 0).eat_mask == 0);
}

TEST_CASE("P-MENU: A on the current slot closes with no pick") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    CHECK(o.cursor == 0);
    StripPad a = Hold();
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.pick.has_value());
}

TEST_CASE("P-MENU: the swap screen's slots: the cursor's entry in the middle, its neighbours each side") {
    using A = std::array<int, kSwapSlots>;
    CHECK(SwapWindow(3, 0) == A{-1, -1, -1, 0, 1, 2, -1});
    CHECK(SwapWindow(3, 2) == A{-1, 0, 1, 2, -1, -1, -1});
    CHECK(SwapWindow(21, 10) == A{7, 8, 9, 10, 11, 12, 13});
    CHECK(SwapWindow(21, 20) == A{17, 18, 19, 20, -1, -1, -1});
    CHECK(SwapWindow(1, 0) == A{-1, -1, -1, 0, -1, -1, -1});
    CHECK(SwapWindow(0, 0) == A{-1, -1, -1, -1, -1, -1, -1});
    CHECK(SwapWindow(3, 3) == A{-1, -1, -1, -1, -1, -1, -1});
}

TEST_CASE("P-MENU: the swap view: every entry's name as the strip words it, its actor, the cursor and the slots") {
    const std::vector<Entry> e{Entry{}, kKinds[0], kKinds[2]};
    FormNames names;
    names["CoopForm_Stalfos"]["USen"] = "Stalfos";
    names["CoopForm_Stalfos"]["JPja"] = "\xe3\x82\xb9\xe3\x82\xbf\xe3\x83\xab\xe3\x83\x95\xe3\x82\xa9\xe3\x82\xb9";
    const auto upper = [](std::string_view w) { return "<" + std::string(w) + ">"; };
    const SwapView v = MakeSwapView(e, 1, upper, names, "ja");
    CHECK(v.cursor == 1);
    CHECK(v.names == std::vector<std::string>{"<Link>", "<Stalchild>", names["CoopForm_Stalfos"]["JPja"]});
    CHECK(v.actors == std::vector<std::string>{"", "CoopForm_Stalchild", "CoopForm_Stalfos"});
    CHECK(v.slots == SwapWindow(3, 1));
    CHECK(SlotName(kKinds[2], nullptr, names, "en-US") == "Stalfos");
    CHECK(SlotName(kKinds[1], nullptr, names, "en-US") == "Moblin");
}

// design-form-unlock-counts phase 3: kinds on the way in the strip.
namespace {

// The kill gate's counts as a stub: kind -> (kills, needed).
ProgressFn Counts(std::map<std::string, Count> counts) {
    return [counts = std::move(counts)](std::string_view enemy) -> std::optional<Count> {
        const auto it = counts.find(std::string(enemy));
        return it == counts.end() ? std::nullopt : std::optional<Count>(it->second);
    };
}

}  // namespace

TEST_CASE("unlock counts: Link, the unlocked kinds, the kinds on the way, then the never-killed kinds") {
    const std::set<std::string> pack{"CoopForm_Stalchild", "CoopForm_Moblin", "CoopForm_Stalfos"};
    const auto e = StripEntries(kKinds, pack, Killed({"Enemy_Stalfos"}),
                                Counts({{"Enemy_Stalchild", {12, 50}}, {"Enemy_Moblin", {0, 4}},
                                        {"Enemy_Stalfos", {9, 8}}}));
    REQUIRE(e.size() == 4);
    CHECK(e[0].IsLink());
    CHECK(e[1].enemy == "Enemy_Stalfos");  // (unlocked first, though the table has it last)
    CHECK_FALSE(e[1].locked);
    CHECK_FALSE(e[1].ShowsCount());        // (9 of 8: earned, no count)
    CHECK(e[2].enemy == "Enemy_Stalchild");
    CHECK(e[2].locked);
    CHECK(e[2].kills == 12);
    CHECK(e[2].needed == 50);
    CHECK(e[3].enemy == "Enemy_Moblin");   // (fix-owner7-forms-hold: never killed, last, "0/4")
    CHECK(e[3].locked);
    CHECK(e[3].kills == 0);
    CHECK(e[3].ShowsCount());
    CHECK(Takeable(e) == 2);
    // No count read yet: nothing on the way, as before this phase.
    CHECK(StripEntries(kKinds, pack, Killed({"Enemy_Stalfos"}), Counts({})).size() == 2);
    // fix-owner7-forms-hold (owner 12-09): a save with nothing killed lists every kind at 0, all locked: the hold
    // has a menu to open (Link takeable only).
    {
        const auto none = StripEntries(kKinds, pack, Killed({}),
                                       Counts({{"Enemy_Stalchild", {0, 50}}, {"Enemy_Moblin", {0, 4}},
                                               {"Enemy_Stalfos", {0, 8}}}));
        REQUIRE(none.size() == 4);
        CHECK(Takeable(none) == 1);
        for (std::size_t i = 1; i < none.size(); ++i) CHECK(none[i].locked);
    }
    // A kind the pack does not have is never listed on the way either.
    CHECK(StripEntries(kKinds, {"CoopForm_Stalfos"}, Killed({}), Counts({{"Enemy_Stalchild", {3, 50}}})).size() == 1);
}

TEST_CASE("build-forms-link-slot-picture-0145: Link's slot's picture is the game's icon of his tunic") {
    const std::set<std::string_view> icons{"Obj_Armor_Child_Normal", "Armor_Adult_Normal", "Armor_Adult_Goron",
                                           "Armor_Adult_Zora"};
    // a child: the child tunic's icon, whatever the reading says he wears
    for (const std::optional<std::string_view> armor :
         {std::optional<std::string_view>{}, std::optional<std::string_view>{""},
          std::optional<std::string_view>{"Armor_Adult_Goron"}, std::optional<std::string_view>{"Obj_Armor_Child_Normal"}}) {
        CHECK(LinkPicture(true, armor) == "Obj_Armor_Child_Normal");
    }
    // an adult: the worn tunic's icon (its actor name), Kokiri when the name is none or unknown
    CHECK(LinkPicture(false, "Armor_Adult_Normal") == "Armor_Adult_Normal");
    CHECK(LinkPicture(false, "Armor_Adult_Goron") == "Armor_Adult_Goron");
    CHECK(LinkPicture(false, "Armor_Adult_Zora") == "Armor_Adult_Zora");
    CHECK(LinkPicture(false, std::nullopt) == "Armor_Adult_Normal");
    CHECK(LinkPicture(false, "") == "Armor_Adult_Normal");
    CHECK(LinkPicture(false, "Armor_Something_Else") == "Armor_Adult_Normal");
    for (const bool child : {true, false}) {
        for (const char* armor : {"", "Armor_Adult_Normal", "Armor_Adult_Goron", "Armor_Adult_Zora", "x"}) {
            const auto p = LinkPicture(child, armor);
            CHECK_FALSE(p.empty());
            CHECK(icons.contains(p));
        }
        CHECK(icons.contains(LinkPicture(child, std::nullopt)));
    }
    // the swap view: Link's entry carries it, the enemies' entries their form actors as before
    const std::vector<Entry> e{Entry{}, kKinds[0], kKinds[2]};
    const SwapView v = MakeSwapView(e, 0, nullptr, {}, "en-US", LinkPicture(false, "Armor_Adult_Zora"));
    CHECK(v.actors == std::vector<std::string>{"Armor_Adult_Zora", "CoopForm_Stalchild", "CoopForm_Stalfos"});
    CHECK(v.names[0] == "Link");
    // (no picture given: Link's stays empty, the enemies' unchanged)
    CHECK(MakeSwapView(e, 0, nullptr, {}, "en-US").actors ==
          std::vector<std::string>{"", "CoopForm_Stalchild", "CoopForm_Stalfos"});
}

TEST_CASE("unlock counts: a slot's name carries 'kills/needed' while not reached, the game's name too") {
    const Entry wolfos("Enemy_Wolfos", "CoopForm_Wolfos", true, 2, 8);
    CHECK(SlotName(wolfos, nullptr, {}, "en-US") == "Wolfos  2/8");
    FormNames names;
    names["CoopForm_Wolfos"]["JPja"] = "\xE3\x82\xA6\xE3\x83\xAB\xE3\x83\x95\xE3\x82\xA9\xE3\x82\xB9";
    CHECK(SlotName(wolfos, nullptr, names, "ja") ==
          "\xE3\x82\xA6\xE3\x83\xAB\xE3\x83\x95\xE3\x82\xA9\xE3\x82\xB9  2/8");
    // The playtest kit (all unlocked): the count shows until earned, then goes.
    CHECK(SlotName(Entry("Enemy_Wolfos", "CoopForm_Wolfos", false, 3, 8), nullptr, {}, "en-US") == "Wolfos  3/8");
    CHECK(SlotName(Entry("Enemy_Wolfos", "CoopForm_Wolfos", false, 8, 8), nullptr, {}, "en-US") == "Wolfos");
    CHECK(SlotName(Entry("Enemy_Wolfos", "CoopForm_Wolfos"), nullptr, {}, "en-US") == "Wolfos");  // (no count known)
    CHECK(SlotName(Entry{}, nullptr, {}, "en-US") == "Link");
    // The swap view words it the same.
    const std::vector<Entry> e{Entry{}, Entry("Enemy_Moblin", "CoopForm_Moblin"), wolfos};
    CHECK(MakeSwapView(e, 2, nullptr, {}, "en-US").names[2] == "Wolfos  2/8");
}

TEST_CASE("unlock counts: a let go on a slot on the way changes nothing, A there does nothing and the strip stays") {
    const std::vector<bool> locked{false, false, true};
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0, 2, locked);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0, 2, locked);
    REQUIRE(o.open);
    CHECK(o.cursor == 2);
    auto a = Hold();
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 16, true, 3, false, 0, 2, locked);
    CHECK(o.refused);
    CHECK(o.open);
    CHECK_FALSE(o.pick);
    o = s.Step({}, Strip::kOpenMs + 32, true, 3, false, 0, 2, locked);
    CHECK(o.closed);
    CHECK(o.refused);
    CHECK_FALSE(o.pick);
    // Moved off it to an unlocked slot: taken.
    s.Step(Hold(), 2000, true, 3, false, 0, 2, locked);
    REQUIRE(s.Step(Hold(), 2000 + Strip::kOpenMs, true, 3, false, 0, 2, locked).open);
    auto left = Hold();
    left.left = true;
    s.Step(left, 2000 + Strip::kOpenMs + 16, true, 3, false, 0, 2, locked);
    o = s.Step({}, 2000 + Strip::kOpenMs + 32, true, 3, false, 0, 2, locked);
    REQUIRE(o.pick);
    CHECK(*o.pick == 1);
    CHECK_FALSE(o.refused);
}

TEST_CASE("unlock counts: the cursor keeps its kind when a slot moves up at its unlock") {
    const std::vector<Entry> before{Entry{}, Entry("Enemy_Moblin", "CoopForm_Moblin"),
                                    Entry("Enemy_Stalfos", "CoopForm_Stalfos", true, 7, 8),
                                    Entry("Enemy_Wolfos", "CoopForm_Wolfos", true, 1, 8)};
    // The Stalfos reaches 8 and the Wolfos is unlocked (both move up among the forms, the order changes): the cursor
    // follows its kind by name.
    const std::vector<Entry> after{Entry{}, Entry("Enemy_Wolfos", "CoopForm_Wolfos"),
                                   Entry("Enemy_Moblin", "CoopForm_Moblin"), Entry("Enemy_Stalfos", "CoopForm_Stalfos")};
    CHECK(Follow(before, 2, after) == 3);
    CHECK(Follow(before, 3, after) == 1);
    CHECK(Follow(before, 0, after) == 0);
    CHECK(Follow(before, 1, {Entry{}}) == 0);  // (gone: kept inside)
    Strip s;
    s.Step(Hold(), 0, true, 4, false, 0, 2);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 4, false, 0, 2).open);
    s.Keep(Follow(before, 2, after));
    const auto o = s.Step({}, Strip::kOpenMs + 16, true, 4, false, 0, 2);
    REQUIRE(o.pick);
    CHECK(*o.pick == 3);
}

// design-form-unlock-counts phase 4: quick swap (the strip opens on the glue's slot).
TEST_CASE("quick swap: as Link a hold and let go takes the slot it opened on, in a form on Link is back to Link") {
    Strip s;
    s.Step(Hold(), 0, true, 3, false, 0, 2);  // (as Link, the last form at slot 2)
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 3, false, 0, 2);
    REQUIRE(o.open);
    CHECK(o.cursor == 2);
    o = s.Step({}, Strip::kOpenMs + 16, true, 3, false, 0, 2);
    REQUIRE(o.pick);
    CHECK(*o.pick == 2);
    // In that form (current 2): opens on Link (open_on 0), let go: Link.
    s.Step(Hold(), 2000, true, 3, true, 2, 0);
    o = s.Step(Hold(), 2000 + Strip::kOpenMs, true, 3, true, 2, 0);
    CHECK(o.cursor == 0);
    o = s.Step({}, 2000 + Strip::kOpenMs + 16, true, 3, true, 2, 0);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
    // An open_on past the strip (it shrank): the last slot.
    s.Step(Hold(), 4000, true, 2, false, 0, 5);
    CHECK(s.Step(Hold(), 4000 + Strip::kOpenMs, true, 2, false, 0, 5).cursor == 1);
    // A tap still does nothing.
    s.Step({}, 4600, true, 2, false, 0, 1);
    s.Step(Hold(), 5000, true, 2, false, 0, 1);
    CHECK_FALSE(s.Step({}, 5100, true, 2, false, 0, 1).pick);
}

// design-fix-496 F2 (row 497): the owner held the strip open in the Wolfos, the cursor on the Wolfos's own slot (no
// change); the form died under it and his let go read that slot as a pick of a NEW Wolfos on his downed Link.
TEST_CASE("fix-497 F2: the strip open over the form's end closes with no pick, the let go after picks nothing") {
    Strip s;
    s.Step(Hold(), 0, true, 3, true, 2);
    auto o = s.Step(Hold(), Strip::kOpenMs, true, 3, true, 2);
    REQUIRE(o.open);
    REQUIRE(o.cursor == 0);  // (in a form on Link)
    StripPad right = Hold();
    right.right = true;
    s.Step(right, Strip::kOpenMs + 16, true, 3, true, 2);
    s.Step(Hold(), Strip::kOpenMs + 32, true, 3, true, 2);
    o = s.Step(right, Strip::kOpenMs + 48, true, 3, true, 2);
    REQUIRE(o.cursor == 2);  // the form's own slot: a let go here is no change
    // The form dies (in_form false, Link's current slot 0), the stick still held in.
    o = s.Step(Hold(), Strip::kOpenMs + 64, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    CHECK_FALSE(o.pick);
    CHECK(std::string(o.closed_by) == "the form ended");
    CHECK(o.cursor == 2);
    CHECK_FALSE(StickToGame(o));  // (the hold stays the strip's until let go)
    // Still held: it does not open again (the hold is spent); the let go picks nothing.
    o = s.Step(Hold(), Strip::kOpenMs * 3, true, 3, false, 0);
    CHECK_FALSE(o.open);
    o = s.Step({}, Strip::kOpenMs * 3 + 16, true, 3, false, 0);
    CHECK_FALSE(o.closed);
    CHECK_FALSE(o.pick);
    // A new hold after works as before.
    s.Step(Hold(), 10000, true, 3, false, 0, 1);
    o = s.Step(Hold(), 10000 + Strip::kOpenMs, true, 3, false, 0, 1);
    CHECK(o.open);
}

TEST_CASE("fix-497 F2: the form ending on the very read of the let go picks nothing either") {
    Strip s;
    s.Step(Hold(), 0, true, 3, true, 2);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 3, true, 2).open);
    StripPad right = Hold();
    right.right = true;
    s.Step(right, Strip::kOpenMs + 16, true, 3, true, 2);
    s.Step(Hold(), Strip::kOpenMs + 32, true, 3, true, 2);
    REQUIRE(s.Step(right, Strip::kOpenMs + 48, true, 3, true, 2).cursor == 2);
    const auto o = s.Step({}, Strip::kOpenMs + 64, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
    // Plain Link opening it and a form starting under it (not by its pick): closed, no pick, too.
    Strip t;
    t.Step(Hold(), 0, true, 3, false, 0, 1);
    REQUIRE(t.Step(Hold(), Strip::kOpenMs, true, 3, false, 0, 1).open);
    const auto p = t.Step(Hold(), Strip::kOpenMs + 16, true, 3, true, 1);
    CHECK(p.closed);
    CHECK_FALSE(p.pick);
    CHECK(std::string(p.closed_by) == "a form started");
}

TEST_CASE("fix-owner8-swap-camera: the right stick never turns the camera through a quick swap") {
    Strip s;
    // An armed hold: the right stick is kept from the camera from its first read, before the strip opens.
    auto p = Hold();
    p.stick_rx = 0.8f;
    auto o = s.Step(p, 0, true, 4, false, 0);
    CHECK_FALSE(o.open);
    CHECK(o.keep_right);
    o = s.Step(p, Strip::kOpenMs - 1, true, 4, false, 0);
    CHECK(o.keep_right);
    o = s.Step(p, Strip::kOpenMs, true, 4, false, 0);
    REQUIRE(o.opened);
    CHECK(o.eat);
    CHECK(o.keep_right);
    // The let go takes with the right stick still out: kept until it is back under kStickOff (any axis).
    p.opener = false;
    o = s.Step(p, Strip::kOpenMs + 16, true, 4, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.eat);
    CHECK(o.keep_right);
    p.stick_rx = Strip::kStickOff;   // (not under it yet)
    CHECK(s.Step(p, Strip::kOpenMs + 32, true, 4, false, 0).keep_right);
    p.stick_rx = 0;
    p.stick_ry = -0.9f;              // (pulled down on the way back: still the swap's)
    CHECK(s.Step(p, Strip::kOpenMs + 48, true, 4, false, 0).keep_right);
    p.stick_ry = 0.1f;
    CHECK_FALSE(s.Step(p, Strip::kOpenMs + 64, true, 4, false, 0).keep_right);
    // Back at the centre: the camera's again, also when pushed again (no stuck camera).
    p.stick_rx = 1.0f;
    CHECK_FALSE(s.Step(p, Strip::kOpenMs + 80, true, 4, false, 0).keep_right);
}

TEST_CASE("fix-owner8-swap-camera: a let go with the right stick centred gives the camera back at once") {
    Strip s;
    s.Step(Hold(), 0, true, 4, false, 0);
    REQUIRE(s.Step(Hold(), Strip::kOpenMs, true, 4, false, 0).opened);
    auto p = Hold();
    p.opener = false;
    const auto o = s.Step(p, Strip::kOpenMs + 16, true, 4, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.keep_right);
    // A tap (no open) and the hold closed by B keep it only while held.
    Strip t;
    auto q = Hold();
    q.stick_rx = 0.6f;
    CHECK(t.Step(q, 0, true, 4, false, 0).keep_right);
    q.opener = false;
    q.stick_rx = 0;
    CHECK_FALSE(t.Step(q, 50, true, 4, false, 0).keep_right);
}

TEST_CASE("fix-owner8-swap-camera: not armed or the game's hold (R3): the right stick stays the camera's") {
    Strip s;
    auto p = Hold();
    p.stick_rx = 0.9f;
    CHECK_FALSE(s.Step(p, 0, false, 4, false, 0).keep_right);       // (not armed: the press is the game's)
    CHECK_FALSE(s.Step(p, Strip::kOpenMs, false, 4, false, 0).keep_right);
    Strip r;
    auto q = Hold();
    q.other = true;     // (both sticks in: OOTRR's Spawn enemies chord, the hold is the game's)
    q.stick_rx = 0.9f;
    CHECK_FALSE(r.Step(q, 0, true, 4, false, 0).keep_right);
    CHECK_FALSE(r.Step(q, Strip::kOpenMs, true, 4, false, 0).keep_right);
}

// fix-form-held-rearm-0144 lock-in (the tester's FIND): a forms button held in from under a menu is never armed again
// by B presses; only letting that very button go arms it (a pad tool that lets go between two calls opens it).
namespace {
// L1's reads: 200 under a menu (not armed), then 200 armed with B pressed at read 10 and 60; true if it ever opened.
bool HeldOverMenuWithB(Strip& s, std::uint64_t& t) {
    bool ever = false;
    for (int i = 0; i < 200; ++i, t += 16) {
        const auto o = s.Step(Hold(), t, false, 2, true, 1);
        ever = ever || o.open || o.pick.has_value();
    }
    for (int i = 0; i < 200; ++i, t += 16) {
        StripPad p = Hold();
        p.cancel = (i == 10 || i == 60);
        const auto o = s.Step(p, t, true, 2, true, 1);
        ever = ever || o.open || o.pick.has_value();
        CHECK(StickToGame(o));   // (the hold stays the game's)
    }
    return ever;
}
}  // namespace

TEST_CASE("form held rearm lock-in L1: held from under a menu, B presses after it: never opened, the hold the game's") {
    Strip s;
    std::uint64_t t = 1000;
    CHECK_FALSE(HeldOverMenuWithB(s, t));
}

TEST_CASE("form held rearm lock-in L2: one read with the button let go arms it, then a 500 ms hold opens") {
    Strip s;
    std::uint64_t t = 1000;
    REQUIRE_FALSE(HeldOverMenuWithB(s, t));
    s.Step({}, t, true, 2, true, 1);   // (the tool's gap: one read with no press)
    t += 16;
    const std::uint64_t from = t;
    bool opened = false;
    for (; t <= from + Strip::kOpenMs + 16 && !opened; t += 16) opened = s.Step(Hold(), t, true, 2, true, 1).opened;
    CHECK(opened);
}
