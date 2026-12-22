// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the pick state machine (lichii/hook/coop_rogue_pick.h; design-rogue-levelup 4.0 / 4.3, phase P0).
#include <doctest/doctest.h>

#include <optional>

#include "coop_rogue_pick.h"

namespace {

namespace pk = CoopRoguePick;
using CoopRogueLevel::Offer;

pk::Pick Three(int level) {
    return {level, {Offer{1, 10}, Offer{2, 30}, Offer{3, 20}}, {"One", "Two", "Three"}, {}};   // (no pictures)
}

std::uint64_t Pad(pk::Picker& p, std::uint64_t b, std::uint64_t now, std::optional<pk::Chosen>& c) {
    std::int32_t s[4] = {100, -200, 300, -400};
    const std::uint64_t out = p.OnPad(b, s, now, c);
    if (p.Open()) {
        for (int i = 0; i < 4; ++i) CHECK(s[i] == 0);
    }
    return out;
}

}  // namespace

TEST_CASE("rogue pick: the queue opens the oldest, the next 0.5 s after the last closed") {
    pk::Picker p;
    CHECK_FALSE(p.Step(0, true).has_value());
    CHECK_FALSE(p.Open());
    p.Queue(Three(2));
    p.Queue(Three(3));
    p.Step(100, true);
    REQUIRE(p.Open());
    CHECK(p.Waiting() == 1);
    CHECK(p.ViewNow(100)->level == 2);
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadA, 200, c);
    REQUIRE(c.has_value());
    CHECK(*c == pk::Chosen{2, 0, 1, false});
    p.Step(200 + pk::kGapMs - 1, true);
    CHECK_FALSE(p.Open());
    p.Step(200 + pk::kGapMs, true);
    REQUIRE(p.Open());
    CHECK(p.ViewNow(800)->level == 3);
}

TEST_CASE("rogue pick: the timer is 30 s solo, 15 s in a session, at 0 the auto-pick") {
    pk::Picker solo;
    solo.Queue(Three(2));
    solo.Step(1000, true);
    CHECK(solo.ViewNow(1000)->seconds_left == 30);
    CHECK(solo.ViewNow(1000 + 29001)->seconds_left == 1);
    CHECK_FALSE(solo.Step(1000 + pk::kSoloMs - 1, true).has_value());
    const auto c = solo.Step(1000 + pk::kSoloMs, true);
    REQUIRE(c.has_value());
    CHECK(*c == pk::Chosen{2, 1, 2, true});   // the highest weight
    pk::Picker session;
    session.Queue(Three(2));
    session.Step(0, false);
    CHECK(session.ViewNow(0)->seconds_left == 15);
    CHECK(session.Step(pk::kSessionMs, false).has_value());
}

TEST_CASE("rogue pick: the cursor turns with Left / Right (edges only, wrapping) and the view rotates") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Step(0, true);
    auto v = *p.ViewNow(0);
    CHECK(v.slots == std::array<int, 3>{2, 0, 1});       // the cursor's offer in the middle slot
    CHECK(v.names == std::array<std::string, 3>{"Three", "One", "Two"});
    CHECK(v.caption == "One");
    CHECK(v.arrows);
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadRight, 10, c);
    Pad(p, pk::kPadRight, 20, c);                      // (held: no second step)
    CHECK(p.Cursor() == 1);
    Pad(p, 0, 30, c);
    Pad(p, pk::kPadStickRight, 40, c);
    CHECK(p.Cursor() == 2);
    v = *p.ViewNow(40);
    CHECK(v.slots == std::array<int, 3>{1, 2, 0});
    CHECK(v.caption == "Three");
    Pad(p, 0, 50, c);
    Pad(p, pk::kPadRight, 60, c);
    CHECK(p.Cursor() == 0);                            // wrapped
    Pad(p, pk::kPadLeft, 70, c);
    CHECK(p.Cursor() == 2);
    CHECK_FALSE(c.has_value());
}

TEST_CASE("rogue pick: fewer than 3 offers do not wrap and hide the empty slot") {
    pk::Picker p;
    p.Queue({4, {Offer{7, 0}, Offer{8, 0}}, {"Heart Refill", "Magic Refill"}, {}});
    p.Step(0, true);
    auto v = *p.ViewNow(0);
    CHECK(v.slots == std::array<int, 3>{pk::kNone, 0, 1});
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadLeft, 10, c);
    CHECK(p.Cursor() == 0);
    Pad(p, pk::kPadRight, 20, c);
    Pad(p, 0, 25, c);
    Pad(p, pk::kPadRight, 30, c);
    CHECK(p.Cursor() == 1);
    CHECK(p.ViewNow(30)->slots == std::array<int, 3>{0, 1, pk::kNone});
}

TEST_CASE("rogue pick: the pad is held while open and the picking A until let go") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    CHECK(Pad(p, pk::kPadA | pk::kPadLeft, 0, c) == (pk::kPadA | pk::kPadLeft));   // (nothing open: as it came)
    Pad(p, 0, 1, c);
    p.Queue(Three(2));
    p.Step(5, true);
    CHECK(Pad(p, pk::kPadLeft, 10, c) == 0);
    CHECK(Pad(p, pk::kPadA | (1ull << 6), 20, c) == 0);
    REQUIRE(c.has_value());
    CHECK_FALSE(p.Open());
    CHECK(Pad(p, pk::kPadA | (1ull << 6), 30, c) == 0);                 // still down: held
    CHECK(Pad(p, pk::kPadA | pk::kPadRight, 40, c) == pk::kPadRight);   // L let go; A still held, Right new
    CHECK(Pad(p, 0, 50, c) == 0);
    CHECK(Pad(p, pk::kPadA, 60, c) == pk::kPadA);                       // a fresh A is Link's again
}

TEST_CASE("rogue pick: Clear ends everything with nothing chosen") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Queue(Three(3));
    p.Step(0, true);
    p.Clear();
    CHECK_FALSE(p.Open());
    CHECK_FALSE(p.Step(100000, true).has_value());
    CHECK_FALSE(p.ViewNow(0).has_value());
}

TEST_CASE("rogue pick P1: held (a menu, the talk, a load) stops the timer and opens nothing") {
    pk::Picker p;
    p.Queue(Three(2));
    CHECK_FALSE(p.Step(0, true, true).has_value());
    CHECK_FALSE(p.Open());                       // (held: nothing opens)
    p.Step(1000, true);
    REQUIRE(p.Open());
    CHECK(p.ViewNow(1000)->seconds_left == 30);
    p.Step(6000, true);
    CHECK_FALSE(p.Step(16000, true, true).has_value());   // 10 s held
    CHECK_FALSE(p.Step(26000, true, true).has_value());   // ... 20 s
    p.Step(26000, true);
    CHECK(p.ViewNow(26000)->seconds_left == 25);  // (5 s ran before the hold, 20 s did not count)
    CHECK_FALSE(p.Step(1000 + pk::kSoloMs + 20000 - 1, true).has_value());
    CHECK(p.Step(1000 + pk::kSoloMs + 20000, true).has_value());
}

TEST_CASE("rogue pick P1: a run's end clears an open pick, the A still down stays held until let go") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Queue(Three(3));
    p.Step(0, false);
    REQUIRE(p.Open());
    std::optional<pk::Chosen> c;
    CHECK(Pad(p, pk::kPadLeft, 10, c) == 0);
    p.Clear();
    CHECK_FALSE(p.Open());
    CHECK(p.Waiting() == 0);
    CHECK_FALSE(p.Step(5000, false).has_value());
    CHECK(Pad(p, pk::kPadA, 5010, c) == pk::kPadA);   // (closed by Clear, not by a press: the pad is Link's again)
    CHECK_FALSE(c.has_value());
}

TEST_CASE("rogue pick P4: B skips (nothing taken), held until let go") {
    pk::Picker p;
    p.Queue(Three(4));
    p.Step(0, true);
    std::optional<pk::Chosen> c;
    CHECK(Pad(p, pk::kPadB, 10, c) == 0);
    REQUIRE(c.has_value());
    CHECK(c->skipped);
    CHECK(c->level == 4);
    CHECK(c->index == pk::kNone);
    CHECK(c->id == 0);
    CHECK_FALSE(c->automatic);
    CHECK_FALSE(p.Open());
    c.reset();
    CHECK(Pad(p, pk::kPadB, 20, c) == 0);              // (the skipping B never reaches Link)
    CHECK(Pad(p, 0, 30, c) == 0);
    CHECK(Pad(p, pk::kPadB, 40, c) == pk::kPadB);      // (Link's again)
    CHECK_FALSE(c.has_value());
}

TEST_CASE("rogue pick P4: X asks a reroll, 2 per run, counted down, the new offers keep the level and the timer") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Queue(Three(3));
    p.Step(1000, true);
    CHECK(p.RerollsLeft() == pk::kRerolls);
    CHECK(p.ViewNow(1000)->rerolls_left == 2);
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadRight, 1010, c);
    CHECK(p.Cursor() == 1);
    Pad(p, pk::kPadX, 1020, c);
    CHECK_FALSE(c.has_value());
    CHECK(p.RerollsLeft() == 1);
    Pad(p, 0, 1030, c);
    Pad(p, pk::kPadX, 1040, c);                        // (one ask at a time: not taken yet)
    CHECK(p.RerollsLeft() == 1);
    const auto r = p.TakeReroll();
    REQUIRE(r.has_value());
    CHECK(*r == 1u);                                   // (the seed's reroll: the run's count so far)
    CHECK_FALSE(p.TakeReroll().has_value());
    CHECK(p.OpenLevel() == 2);
    pk::Pick fresh{2, {Offer{7, 10}, Offer{8, 10}, Offer{9, 10}}, {"Seven", "Eight", "Nine"}, {"Item_Bomb", "", ""}};
    p.Reroll(fresh);
    CHECK(p.Cursor() == 0);
    const auto v = p.ViewNow(2000);
    REQUIRE(v.has_value());
    CHECK(v->level == 2);
    CHECK(v->caption == "Seven");
    CHECK(v->pictures[1] == "Item_Bomb");              // (the middle slot shows the offer under the cursor)
    CHECK(v->seconds_left == 29);                      // (the timer runs on)
    Pad(p, 0, 2010, c);
    Pad(p, pk::kPadX, 2020, c);
    CHECK(*p.TakeReroll() == 2u);
    CHECK(p.RerollsLeft() == 0);
    Pad(p, 0, 2030, c);
    Pad(p, pk::kPadX, 2040, c);                        // (none left: X does nothing)
    CHECK_FALSE(p.TakeReroll().has_value());
    Pad(p, 0, 2050, c);
    Pad(p, pk::kPadA, 2060, c);
    REQUIRE(c.has_value());
    CHECK(c->id == 7);
    CHECK(p.RerollsLeft() == 0);                       // (per run: the next level has none either)
    p.Clear();                                         // (a new run)
    CHECK(p.RerollsLeft() == pk::kRerolls);
}

TEST_CASE("trial-midrun P4: a rejoin keeps the rerolls I had left, never more than a run has") {
    pk::Picker p;
    p.Clear();
    p.KeepRerolls(1);
    CHECK(p.RerollsLeft() == 1);
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Step(1000, true);
    Pad(p, pk::kPadX, 1010, c);
    CHECK(*p.TakeReroll() == 2u);   // (the run's second reroll: another seed than the first)
    p.KeepRerolls(9);
    CHECK(p.RerollsLeft() == pk::kRerolls);
    p.KeepRerolls(-1);
    CHECK(p.RerollsLeft() == 0);
}

TEST_CASE("rogue pick P4: a reroll asked but never rolled is given back when the pick closes") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Step(0, true);
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadX, 10, c);
    CHECK(p.RerollsLeft() == 1);
    const auto auto_pick = p.Step(pk::kSoloMs, true);   // (the timer ends it before the glue rolled)
    REQUIRE(auto_pick.has_value());
    CHECK(p.RerollsLeft() == 2);
    CHECK_FALSE(p.TakeReroll().has_value());
}

TEST_CASE("rogue pick W1b: what the offer under the cursor does, by the cursor, also after a reroll") {
    pk::Picker p;
    pk::Pick first = Three(2);
    first.abouts = {"", "Two does this", "Three does that"};
    p.Queue(first);
    p.Step(0, true);
    CHECK(p.ViewNow(0)->about.empty());
    std::optional<pk::Chosen> c;
    Pad(p, pk::kPadRight, 10, c);
    CHECK(p.ViewNow(10)->about == "Two does this");
    pk::Pick again = Three(2);
    again.abouts = {"One anew"};
    p.Reroll(again);
    CHECK(p.ViewNow(20)->about == "One anew");
    p.Reroll(Three(2));   // (none given: none shown)
    CHECK(p.ViewNow(30)->about.empty());
}

// fix-trial-pick-nav-0144 (owner rc-0144-3: "card selection cannot be navigated"): the emulator gives no stick direction
// bits, only the axes; the keyboard's move keys drive the same axes. Each source turns the cursor on its own.
TEST_CASE("rogue pick: the left stick's axis alone turns the cursor, one step per push (no stick bits)") {
    pk::Picker p;
    p.Queue(Three(2));
    p.Step(0, true);
    REQUIRE(p.Open());
    std::optional<pk::Chosen> c;
    const auto stick = [&](std::int32_t x, std::uint64_t now) {
        std::int32_t s[4] = {x, 0, 0, 0};
        const std::uint64_t out = p.OnPad(0, s, now, c);
        CHECK(out == 0);
        CHECK(s[0] == 0);   // (the stick held from Link while open)
    };
    stick(30000, 10);                  // pushed right: one step
    CHECK(p.Cursor() == 1);
    stick(32767, 20);                  // still held: no more
    stick(15000, 30);                  // eased back but past the let-go line: still the same push
    CHECK(p.Cursor() == 1);
    stick(0, 40);                      // centred
    stick(25000, 50);                  // a new push
    CHECK(p.Cursor() == 2);
    stick(0, 60);
    stick(-25000, 70);                 // left
    CHECK(p.Cursor() == 1);
    stick(-5000, 80);
    stick(-21000, 90);
    CHECK(p.Cursor() == 0);
    stick(0, 100);
    stick(-21000, 110);                // wraps over 3 offers
    CHECK(p.Cursor() == 2);
    CHECK(p.ViewNow(110)->caption == "Three");
    stick(0, 120);
    stick(19999, 130);                 // under the push line: nothing
    CHECK(p.Cursor() == 2);
    REQUIRE_FALSE(c.has_value());
}

TEST_CASE("rogue pick: the D-pad and the stick bits still turn it, a stick pushed as it opens is no step") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    std::int32_t s[4] = {30000, 0, 0, 0};
    p.OnPad(0, s, 0, c);               // (closed: the push is Link's)
    p.Queue(Three(2));
    p.Step(10, true);
    REQUIRE(p.Open());
    std::int32_t s2[4] = {30000, 0, 0, 0};
    p.OnPad(0, s2, 20, c);             // the same push, now open: no step
    CHECK(p.Cursor() == 0);
    CHECK(Pad(p, pk::kPadRight, 30, c) == 0);
    CHECK(p.Cursor() == 1);
    Pad(p, 0, 40, c);
    Pad(p, pk::kPadStickLeft, 50, c);
    CHECK(p.Cursor() == 0);
    Pad(p, 0, 60, c);
    Pad(p, pk::kPadLeft, 70, c);
    CHECK(p.Cursor() == 2);
    Pad(p, 0, 80, c);
    Pad(p, pk::kPadA, 90, c);
    REQUIRE(c.has_value());
    CHECK(c->index == 2);
    CHECK(c->id == 3);
}

// rc item 8 (owner 12-19: "enemies can attack players while they pick a gift/card")
TEST_CASE("rogue pick: the party's pause is on while any player picks, off once all have picked") {
    pk::PartyPause pp;
    CHECK_FALSE(pp.Step(false, false, 0));
    CHECK(pp.Step(true, false, 100));         // my pick
    CHECK(pp.Step(true, true, 200));          // mine and another's
    CHECK(pp.Step(false, true, 300));         // I picked, another still picks: still on
    CHECK_FALSE(pp.Step(false, false, 400));  // every player has picked
    CHECK(pp.Step(false, true, 1000));        // another's, alone
    CHECK(pp.Step(false, true, 1000 + pk::PartyPause::kOthersMostMs));
    CHECK_FALSE(pp.Step(false, true, 1001 + pk::PartyPause::kOthersMostMs));   // a flag left set: never for ever
    CHECK(pp.Step(true, true, 2000 + pk::PartyPause::kOthersMostMs));          // mine still counts
    CHECK_FALSE(pp.Step(false, false, 3000 + pk::PartyPause::kOthersMostMs));
    CHECK(pp.Step(false, true, 4000 + pk::PartyPause::kOthersMostMs));         // a new stretch counts again
}
