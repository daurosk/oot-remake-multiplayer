// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the pick state machine (lichii/hook/coop_rogue_pick.h; design-rogue-levelup 4.0 / 4.3, phase P0).
#include <doctest/doctest.h>

#include <optional>

#include "coop_dbno.h"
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

// The same, the pick's guard over (fix-trial-pick-press-guard-0153): `now` counts from the guard's end.
std::uint64_t Later(pk::Picker& p, std::uint64_t b, std::uint64_t now, std::optional<pk::Chosen>& c) {
    return Pad(p, b, now + pk::kGuardMs, c);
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
    Later(p, pk::kPadA, 200, c);
    REQUIRE(c.has_value());
    CHECK(*c == pk::Chosen{2, 0, 1, false});
    p.Step(200 + pk::kGuardMs + pk::kGapMs - 1, true);
    CHECK_FALSE(p.Open());
    p.Step(200 + pk::kGuardMs + pk::kGapMs, true);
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
    CHECK(Later(p, pk::kPadA | pk::kPadLeft, 0, c) == (pk::kPadA | pk::kPadLeft));   // (nothing open: as it came)
    Later(p, 0, 1, c);
    p.Queue(Three(2));
    p.Step(5, true);
    CHECK(Later(p, pk::kPadLeft, 10, c) == 0);
    CHECK(Later(p, pk::kPadA | (1ull << 6), 20, c) == 0);
    REQUIRE(c.has_value());
    CHECK_FALSE(p.Open());
    CHECK(Later(p, pk::kPadA | (1ull << 6), 30, c) == 0);                 // still down: held
    CHECK(Later(p, pk::kPadA | pk::kPadRight, 40, c) == pk::kPadRight);   // L let go; A still held, Right new
    CHECK(Later(p, 0, 50, c) == 0);
    CHECK(Later(p, pk::kPadA, 60, c) == pk::kPadA);                       // a fresh A is Link's again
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
    CHECK(Later(p, pk::kPadB, 10, c) == 0);
    REQUIRE(c.has_value());
    CHECK(c->skipped);
    CHECK(c->level == 4);
    CHECK(c->index == pk::kNone);
    CHECK(c->id == 0);
    CHECK_FALSE(c->automatic);
    CHECK_FALSE(p.Open());
    c.reset();
    CHECK(Later(p, pk::kPadB, 20, c) == 0);              // (the skipping B never reaches Link)
    CHECK(Later(p, 0, 30, c) == 0);
    CHECK(Later(p, pk::kPadB, 40, c) == pk::kPadB);      // (Link's again)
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
    Later(p, pk::kPadRight, 1010, c);
    CHECK(p.Cursor() == 1);
    Later(p, pk::kPadX, 1020, c);
    CHECK_FALSE(c.has_value());
    CHECK(p.RerollsLeft() == 1);
    Later(p, 0, 1030, c);
    Later(p, pk::kPadX, 1040, c);                        // (one ask at a time: not taken yet)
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
    Later(p, 0, 2010, c);
    Later(p, pk::kPadX, 2020, c);
    CHECK(*p.TakeReroll() == 2u);
    CHECK(p.RerollsLeft() == 0);
    Later(p, 0, 2030, c);
    Later(p, pk::kPadX, 2040, c);                        // (none left: X does nothing)
    CHECK_FALSE(p.TakeReroll().has_value());
    Later(p, 0, 2050, c);
    Later(p, pk::kPadA, 2060, c);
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
    Later(p, pk::kPadX, 1010, c);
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
    Later(p, pk::kPadX, 10, c);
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
    CHECK(Later(p, pk::kPadRight, 30, c) == 0);
    CHECK(p.Cursor() == 1);
    Later(p, 0, 40, c);
    Later(p, pk::kPadStickLeft, 50, c);
    CHECK(p.Cursor() == 0);
    Later(p, 0, 60, c);
    Later(p, pk::kPadLeft, 70, c);
    CHECK(p.Cursor() == 2);
    Later(p, 0, 80, c);
    Later(p, pk::kPadA, 90, c);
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

TEST_CASE("rogue pick: my world is not held in a load nor while an area load of mine is under way, and is after it") {
    pk::PartyPause pp;
    CHECK(pk::HoldsWorld(pp, true, false, false, true, false, 100));
    CHECK(pk::HoldsWorld(pp, true, false, false, false, true, 200));
    CHECK_FALSE(pk::HoldsWorld(pp, true, false, true, true, true, 300));    // Adult Link's load: mine or another's pick
    CHECK_FALSE(pk::HoldsWorld(pp, true, true, false, true, true, 400));    // the load itself
    CHECK_FALSE(pk::HoldsWorld(pp, false, false, false, true, true, 500));  // no run in play
    CHECK(pk::HoldsWorld(pp, true, false, false, false, true, 600));        // arrived, somebody still chooses
}

// ---- fix-trial-party-pause-and-card-0153: which picks of mine hold the party's world ----
TEST_CASE("rogue pick: a pick that waits under a menu holds nobody, and does from the menu's end, open or not") {
    namespace lv = CoopRogueLevel;
    pk::Picker p;
    p.Queue(Three(2));
    p.Step(1000, false, true);   // (the inventory is up as the level comes)
    CHECK_FALSE(lv::Choosing(p.Open(), p.Waiting(), 0, true));
    CHECK_FALSE(lv::Choosing(p.Open(), p.Waiting(), 3, true));   // (more levels owed: the same)
    p.Step(9000, false, false);  // (the menu is left: it opens)
    REQUIRE(p.Open());
    CHECK(lv::Choosing(p.Open(), p.Waiting(), 0, false));
    p.Step(9100, false, true);   // (an event over the open pick: it still counts)
    REQUIRE(p.Open());
    CHECK(lv::Choosing(p.Open(), p.Waiting(), 0, true));
}

TEST_CASE("rogue pick: no frame runs between two picks when the timer ends the first with a level still owed") {
    namespace lv = CoopRogueLevel;
    pk::Picker p;
    std::size_t owed = 2;        // (the glue queues one owed level a step, once the picker is empty)
    int took = 0;
    bool all = true;
    for (std::uint64_t now = 1000; took < 2; now += 16) {
        REQUIRE(now < 1000 + 3 * pk::kSessionMs);
        if (owed > 0 && !p.Open() && p.Waiting() == 0) {
            p.Queue(Three(static_cast<int>(4 - owed)));
            --owed;
        }
        if (p.Step(now, false, false)) ++took;
        if (took < 2) all = all && lv::Choosing(p.Open(), p.Waiting(), owed, false);
    }
    CHECK(all);
    CHECK_FALSE(lv::Choosing(p.Open(), p.Waiting(), owed, false));   // (every level answered: the world runs)
}

// ---- owner-trial-pick-while-downed-0152: downed or watching, the pick is still mine ----
namespace {

// hos_coop_pad's order (hookshot/src/coop_hookshot.cpp): down but not out takes its part of the read, then the pick.
struct DownPad {
    pk::Picker p;
    std::optional<pk::Chosen> chosen;
    CoopDbno::State state = CoopDbno::State::downed;
    CoopDbno::MenuPress a;   // (A as the rules read it: give up, next player)
    CoopDbno::UpPad pad;     // (what the pick and the game get of the read)
    CoopDbno::Pad game;      // what the game got
    bool rules_a = false;

    // (`now` from the end of the first pick's guard, as Later)
    void Read(std::uint64_t buttons, std::int32_t x, std::uint64_t now) {
        CoopDbno::Pad in;
        in.buttons = buttons;
        in.stick = {x, 0, 0, 0};
        const bool page = p.Open();
        const bool down = state != CoopDbno::State::up;
        rules_a = a.Step((buttons & CoopDbno::pad::a) != 0, page && down);
        const CoopDbno::Pad cut =
            down ? pad.StepDown(state, false, in, false, page) : pad.Step(in, false, false, false);
        std::int32_t s[4] = {cut.stick[0], cut.stick[1], cut.stick[2], cut.stick[3]};
        game.buttons = p.OnPad(cut.buttons, s, now + pk::kGuardMs, chosen, pk::Raw{buttons, x});
        for (int i = 0; i < 4; ++i) game.stick[i] = s[i];
    }
};

}  // namespace

TEST_CASE("rogue pick, downed or watching: the D-pad, the stick, A, B and X are the pick's, nothing reaches the rules") {
    for (const auto state : {CoopDbno::State::downed, CoopDbno::State::spectating}) {
        DownPad d;
        d.state = state;
        d.p.Queue(Three(2));
        d.p.Queue(Three(3));
        d.Read(0, 0, 1);
        d.p.Step(5, false);
        REQUIRE(d.p.Open());
        d.Read(pk::kPadRight, 0, 10);
        CHECK(d.p.Cursor() == 1);
        d.Read(0, 0, 20);
        d.Read(0, 30000, 30);   // (the whole stick, not the crawl's slow walk)
        CHECK(d.p.Cursor() == 2);
        CHECK(d.game.stick[0] == 0);
        d.Read(0, 0, 40);
        d.Read(pk::kPadX, 0, 50);
        CHECK(d.p.RerollsLeft() == pk::kRerolls - 1);
        d.Read(pk::kPadA, 0, 60);
        REQUIRE(d.chosen.has_value());
        CHECK(d.chosen->index == 2);
        CHECK_FALSE(d.chosen->automatic);
        CHECK_FALSE(d.rules_a);
        for (int i = 0; i < 5; ++i) {   // held over the close: no give up, no next player, nothing to the game
            d.Read(pk::kPadA, 0, 70 + i);
            CHECK_FALSE(d.rules_a);
            CHECK(d.game.buttons == 0);
        }
        // The next pick: B skips it.
        d.Read(0, 0, 80);
        d.chosen.reset();
        d.p.Step(60 + pk::kGuardMs + pk::kGapMs, false);
        REQUIRE(d.p.Open());
        d.Read(pk::kPadB, 0, 1200);
        REQUIRE(d.chosen.has_value());
        CHECK(d.chosen->skipped);
        // No pick: the rules' pad and their A again.
        d.Read(0, 0, 1210);
        d.Read(pk::kPadA | pk::kPadX, 0, 1220);
        CHECK(d.rules_a);
        CHECK(d.game.buttons == 0);
    }
}

TEST_CASE("rogue pick, downed: an A held (the give up) as the pick opens takes nothing until pressed again") {
    DownPad d;
    d.Read(pk::kPadA, 0, 1);
    CHECK(d.rules_a);
    d.p.Queue(Three(2));
    d.p.Step(5, false);
    REQUIRE(d.p.Open());
    d.Read(pk::kPadA, 0, 10);
    CHECK_FALSE(d.chosen.has_value());
    CHECK_FALSE(d.rules_a);   // (the give up does not run on under the pick)
    d.Read(0, 0, 20);
    d.Read(pk::kPadA, 0, 30);
    CHECK(d.chosen.has_value());
}

TEST_CASE("rogue pick, downed: a bleed-out or a revive while it is open keeps the pick, and the picking A held") {
    DownPad d;
    d.Read(0, 0, 1);
    d.p.Queue(Three(2));
    d.p.Step(5, false);
    d.Read(pk::kPadRight, 0, 10);
    d.state = CoopDbno::State::spectating;   // bled out
    d.Read(0, 0, 20);
    CHECK(d.p.Cursor() == 1);
    d.Read(pk::kPadA, 0, 30);
    REQUIRE(d.chosen.has_value());
    CHECK(d.chosen->index == 1);
    d.Read(pk::kPadA, 0, 40);
    d.state = CoopDbno::State::up;           // brought up with that A still down: not Link's until let go
    d.Read(pk::kPadA, 0, 50);
    CHECK(d.game.buttons == 0);
    d.Read(0, 0, 60);
    d.Read(pk::kPadA, 0, 70);
    CHECK(d.game.buttons == pk::kPadA);
}

TEST_CASE("rogue pick, up beside a downed player: B skips though the revive keeps it from the game") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    std::int32_t s[4] = {0, 0, 0, 0};
    p.OnPad(0, s, 1, c, pk::Raw{});
    p.Queue(Three(2));
    p.Step(5, false);
    CoopDbno::Pad in;
    in.buttons = pk::kPadB;
    p.OnPad(CoopDbno::ReviverPad(in).buttons, s, 10 + pk::kGuardMs, c, pk::Raw{in.buttons, 0});
    REQUIRE(c.has_value());
    CHECK(c->skipped);
}

// ---- fix-trial-pick-press-guard-0153: a button hammered in the fight is no answer to a card not seen yet ----
TEST_CASE("rogue pick guard: A, B and X pressed right after it opens do nothing, a fresh press after the guard counts") {
    for (const std::uint64_t b : {pk::kPadA, pk::kPadB, pk::kPadX}) {
        pk::Picker p;
        std::optional<pk::Chosen> c;
        Pad(p, 0, 990, c);
        p.Queue(Three(2));
        p.Step(1000, true);
        REQUIRE(p.Open());
        for (std::uint64_t at = 1016; at < 1000 + pk::kGuardMs; at += 100) {   // (hammered)
            CHECK(Pad(p, b, at, c) == 0);
            CHECK(Pad(p, 0, at + 50, c) == 0);
        }
        CHECK_FALSE(c.has_value());
        CHECK(p.Open());
        CHECK(p.RerollsLeft() == pk::kRerolls);
        Pad(p, 0, 1000 + pk::kGuardMs, c);
        Pad(p, b, 1016 + pk::kGuardMs, c);
        CHECK(c.has_value() == (b != pk::kPadX));
        CHECK(p.RerollsLeft() == pk::kRerolls - (b == pk::kPadX ? 1 : 0));
    }
}

TEST_CASE("rogue pick guard: a press in the guard held past its end does nothing until let go and pressed again") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Step(1000, true);
    for (std::uint64_t at = 1100; at < 1000 + 3 * pk::kGuardMs; at += 16) Pad(p, pk::kPadA, at, c);
    CHECK_FALSE(c.has_value());
    REQUIRE(p.Open());
    Pad(p, 0, 3000, c);
    Pad(p, pk::kPadA, 3016, c);
    REQUIRE(c.has_value());
    CHECK(c->index == 0);
}

TEST_CASE("rogue pick guard: the cursor turns in the guard") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Step(1000, true);
    Pad(p, pk::kPadRight, 1016, c);
    CHECK(p.Cursor() == 1);
}

TEST_CASE("rogue pick guard: the next pick of the queue has its own guard") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Queue(Three(3));
    p.Step(1000, true);
    Pad(p, 0, 1990, c);
    Pad(p, pk::kPadA, 2000, c);
    REQUIRE(c.has_value());
    c.reset();
    Pad(p, 0, 2100, c);
    p.Step(2000 + pk::kGapMs, true);
    REQUIRE(p.Open());
    Pad(p, pk::kPadA, 2016 + pk::kGapMs, c);   // (a second A half a second behind the first)
    CHECK_FALSE(c.has_value());
    Pad(p, 0, 2100 + pk::kGapMs, c);
    Pad(p, pk::kPadA, 2000 + pk::kGapMs + pk::kGuardMs, c);
    REQUIRE(c.has_value());
    CHECK(c->level == 3);
}

TEST_CASE("rogue pick guard: cards rolled again are not taken, skipped or rolled again by a double tap") {
    for (const std::uint64_t b : {pk::kPadA, pk::kPadB, pk::kPadX}) {
        pk::Picker p;
        std::optional<pk::Chosen> c;
        p.Queue(Three(2));
        p.Step(1000, true);
        Pad(p, pk::kPadX, 5000, c);
        p.Step(5016, true);
        REQUIRE(p.TakeReroll().has_value());
        p.Reroll(Three(2));
        Pad(p, 0, 5050, c);
        Pad(p, b, 5100, c);
        CHECK_FALSE(c.has_value());
        CHECK(p.RerollsLeft() == pk::kRerolls - 1);
        Pad(p, 0, 5200, c);
        Pad(p, b, 5016 + pk::kRerollGuardMs, c);
        CHECK(c.has_value() == (b != pk::kPadX));
        CHECK(p.RerollsLeft() == pk::kRerolls - (b == pk::kPadX ? 2 : 1));
    }
}

TEST_CASE("rogue pick guard: a menu or a load over the page stops the guard with the timer") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Step(1000, true);
    p.Step(1100, true, true);
    p.Step(4000, true, true);   // (3 s held)
    p.Step(4016, true);
    Pad(p, 0, 4020, c);
    Pad(p, pk::kPadB, 4030, c);   // (the B that closed the menu)
    CHECK_FALSE(c.has_value());
    Pad(p, 0, 4040, c);
    Pad(p, pk::kPadB, 4000 + pk::kGuardMs, c);
    CHECK(c.has_value());
}

TEST_CASE("rogue pick: closed by the timer or by the run's end, what is down is held from Link until let go") {
    for (const bool timer : {true, false}) {
        pk::Picker p;
        std::optional<pk::Chosen> c;
        p.Queue(Three(2));
        p.Step(1000, true);
        Pad(p, pk::kPadA | pk::kPadB, 1100, c);
        CHECK_FALSE(c.has_value());
        if (timer) {
            CHECK(p.Step(1000 + pk::kSoloMs, true).has_value());
        } else {
            p.Clear();
        }
        REQUIRE_FALSE(p.Open());
        CHECK(p.Holding());   // (the glue keeps reading the pad for it with the run gone)
        CHECK(Pad(p, pk::kPadA | pk::kPadB, 31016, c) == 0);
        CHECK(Pad(p, pk::kPadB | pk::kPadRight, 31032, c) == pk::kPadRight);
        CHECK(Pad(p, pk::kPadA, 31048, c) == pk::kPadA);
        CHECK_FALSE(p.Holding());
    }
}

TEST_CASE("rogue pick: an auto-pick with no page up keeps nothing from Link") {
    pk::Picker p;
    std::optional<pk::Chosen> c;
    CHECK(Pad(p, pk::kPadB, 10, c) == pk::kPadB);
    p.Queue(Three(2));
    CHECK(p.AutoNow(20).has_value());
    CHECK(Pad(p, pk::kPadB, 30, c) == pk::kPadB);
}

TEST_CASE("design-trial-feats-0153: a feat's reroll: 3 in the run, each its own seed, at most 4 with every bonus") {
    pk::Picker p;
    p.Clear();
    CHECK(p.Most() == pk::kRerolls);
    p.SetMost(p.Most() + 1);
    CHECK(p.RerollsLeft() == 3);
    std::optional<pk::Chosen> c;
    p.Queue(Three(2));
    p.Step(1000, true);
    std::uint64_t at = 1010;
    for (std::uint32_t n = 1; n <= 3; ++n) {
        at += 2000;
        p.Step(at, true);
        Later(p, pk::kPadX, at, c);
        const auto asked = p.TakeReroll();
        REQUIRE(asked.has_value());
        CHECK(*asked == n);
        p.Reroll(Three(2));
        Later(p, 0, at + 1000, c);
    }
    CHECK(p.RerollsLeft() == 0);
    p.SetMost(9);   // (those used stay used)
    CHECK(p.Most() == pk::kMostRerolls);
    CHECK(p.RerollsLeft() == 1);
    p.Clear();      // (another run: as without a feat until it gives again)
    CHECK(p.RerollsLeft() == pk::kRerolls);
    p.SetMost(3);   // (a rejoin: what the run gave, then what I had left)
    p.KeepRerolls(3);
    CHECK(p.RerollsLeft() == 3);
}
