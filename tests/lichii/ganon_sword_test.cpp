// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_ganon_sword.h"

using namespace CoopGanonSword;

namespace {
struct Fight {
    Moment m;
    Moment::Look look{77, 0, true, 0};
    std::uint64_t now = 50'000;
    Said Run(std::uint64_t ms) {  // the first thing said, else nothing
        for (const std::uint64_t end = now + ms; now < end;) {
            now += 100;
            if (const Said s = m.See(look, now); s != Said::nothing) return s;
        }
        return Said::nothing;
    }
};
}  // namespace

TEST_CASE("ganon sword: one look with nobody there ends the moment: no walk of a fight that goes on may give it") {
    // (helper speed switched off gave it every walk: the moment began anew each time and held nothing)
    Fight f;
    f.Run(1'000);
    f.look.sequence = kEndure;
    REQUIRE(f.Run(100) == Said::began);
    f.look.helpers = 3;
    CHECK(f.Run(5'000) == Said::nothing);
    CHECK(f.m.On(f.now));
    CHECK(f.m.See({}, f.now) == Said::off);
    CHECK_FALSE(f.m.On(f.now));
    CHECK_FALSE(f.m.Hold());
}

TEST_CASE("ganon sword: both arms broken: taken until his wave is beaten, his step held as long") {
    Fight f;
    CHECK(f.Run(1'000) == Said::nothing);
    CHECK(f.m.Hold());  // (held before the step begins)
    CHECK_FALSE(f.m.On(f.now));
    f.look.sequence = kEndure;
    CHECK(f.Run(100) == Said::began);
    CHECK(f.m.On(f.now));
    f.look.helpers = 3;
    CHECK(f.Run(20'000) == Said::nothing);
    f.look.helpers = 0;  // one is beaten, the next comes 1.5 s later
    CHECK(f.Run(1'500) == Said::nothing);
    f.look.helpers = 1;
    CHECK(f.Run(5'000) == Said::nothing);
    f.look.helpers = 0;
    CHECK(f.Run(kClearMs + 200) == Said::beaten);
    CHECK_FALSE(f.m.On(f.now));
    CHECK_FALSE(f.m.Hold());
    CHECK(f.Run(5'000) == Said::nothing);  // once only
    f.look.sequence = 2;
    CHECK(f.Run(60'000) == Said::nothing);
    CHECK_FALSE(f.m.Stuck(f.now));
}

TEST_CASE("ganon sword: it ends by itself: no helper came, 75 s, one player left, no walk") {
    Fight none;
    none.look.sequence = kEndure;
    CHECK(none.Run(100) == Said::began);
    CHECK(none.Run(kNoneMs - 200) == Said::nothing);
    CHECK(none.Run(400) == Said::late);

    Fight cap;
    cap.look.sequence = kEndure;
    cap.look.helpers = 2;
    CHECK(cap.Run(100) == Said::began);
    CHECK(cap.Run(kCapMs - 200) == Said::nothing);
    CHECK(cap.Run(400) == Said::late);
    CHECK(cap.Run(kStuckMs - 200) == Said::nothing);
    CHECK_FALSE(cap.m.Stuck(cap.now));
    CHECK(cap.Run(400) == Said::nothing);
    CHECK(cap.m.Stuck(cap.now));  // he still endures: put on

    Fight one;
    one.look.sequence = kEndure;
    CHECK(one.Run(100) == Said::began);
    one.look.on = false;
    CHECK(one.Run(100) == Said::off);
    CHECK_FALSE(one.m.Hold());

    Fight gone;
    gone.look.sequence = kEndure;
    CHECK(gone.Run(100) == Said::began);
    CHECK(gone.m.On(gone.now + kFreshMs - 1));
    CHECK_FALSE(gone.m.On(gone.now + kFreshMs));
    gone.look = {};
    CHECK(gone.Run(100) == Said::off);
}

TEST_CASE("ganon sword: alone nothing is taken and nothing held") {
    Fight f;
    f.look.on = false;
    f.look.sequence = kEndure;
    CHECK(f.Run(60'000) == Said::nothing);
    CHECK_FALSE(f.m.Hold());
    CHECK_FALSE(f.m.On(f.now));
}

TEST_CASE("ganon sword: a new try has its own moment") {
    Fight f;
    f.look.sequence = kEndure;
    CHECK(f.Run(100) == Said::began);
    CHECK(f.Run(kNoneMs + 200) == Said::late);
    f.look.actor = 78;
    f.look.sequence = 0;
    CHECK(f.Run(1'000) == Said::nothing);
    f.look.sequence = kEndure;
    CHECK(f.Run(100) == Said::began);
}

TEST_CASE("ganon sword: the hand: the Master Sword goes, and comes back whatever was taken up meanwhile") {
    Hand h;
    Hand::Look l{true, false, kMaster, kMaster, std::nullopt};
    CHECK_FALSE(h.Step(l, 1'000).remove);  // (a menu is open)
    l.ready = true;
    auto did = h.Step(l, 1'100);
    CHECK(did.remove);
    REQUIRE(did.flag);
    CHECK(did.flag->empty());
    CHECK_FALSE(did.line.empty());
    l.flag = "";
    CHECK_FALSE(h.Step(l, 1'200).remove);
    did = h.Step(l, 1'100 + Hand::kAgainMs);  // still on him: asked again, said once
    CHECK(did.remove);
    CHECK(did.line.empty());
    l.body = "";
    CHECK_FALSE(h.Step(l, 10'000).remove);
    l.flag = l.body = "Weapon_Sword_Biggoron";  // (his own choice in the menu)
    did = h.Step(l, 20'000);
    CHECK_FALSE(did.remove);
    CHECK_FALSE(did.flag);

    l.taken = false;
    did = h.Step(l, 30'000);
    CHECK(did.equip);
    CHECK(did.flag == kMaster);
    l.flag = kMaster;
    CHECK(h.Step(l, 33'000).equip);  // the flag is in, the sword not yet
    l.body = kMaster;
    did = h.Step(l, 36'000);
    CHECK_FALSE(did.equip);
    CHECK_FALSE(did.line.empty());
    CHECK_FALSE(h.Ours());
    CHECK(h.Step(l, 40'000).line.empty());
}

TEST_CASE("ganon sword: a player with another sword keeps it, and gets none back") {
    Hand h;
    Hand::Look l{true, true, "Weapon_Sword_Biggoron", "Weapon_Sword_Biggoron", std::nullopt};
    auto did = h.Step(l, 1'000);
    CHECK_FALSE(did.remove);
    CHECK_FALSE(did.flag);
    l.taken = false;
    did = h.Step(l, 5'000);
    CHECK_FALSE(did.flag);
    CHECK_FALSE(did.equip);
    CHECK(did.line.empty());
}

namespace {
// Taken in a try, as the fight does it.
Hand Taken(Hand::Look& l) {
    Hand h;
    l = {true, true, kMaster, kMaster, 1};
    CHECK(h.Step(l, 1'000).remove);
    l.flag = l.body = "";
    l.taken = false;
    return h;
}
}  // namespace

TEST_CASE("ganon sword: no Master Sword in the pouch: none is given") {
    Hand::Look l;
    Hand h = Taken(l);
    l.pouch = 0;
    auto did = h.Step(l, 10'000);
    CHECK_FALSE(did.flag);
    CHECK_FALSE(did.equip);
    l.pouch = 1;  // (the game gave it back: then ours too)
    CHECK(h.Step(l, 20'000).equip);

    Hand unread = Taken(l);  // (not read: we took it, so it is there)
    l.pouch.reset();
    CHECK(unread.Step(l, 10'000).equip);
}

TEST_CASE("ganon sword: a save load in between: the next try has nothing of the last one") {
    Hand::Look l;
    Hand h = Taken(l);
    h.Load(false, 9'000);
    CHECK_FALSE(h.Ours());
    l.ready = false;
    CHECK_FALSE(h.Step(l, 10'000).equip);
    CHECK_FALSE(h.Busy());
    l.ready = true;
    CHECK_FALSE(h.Step(l, 20'000).equip);

    Hand t = Taken(l);  // Try Again into the first half: the game has the sword out of the pouch
    t.Load(true, 9'000);
    l.ready = false;
    CHECK_FALSE(t.Step(l, 10'000).equip);
    l.ready = true;
    l.pouch = 0;
    CHECK_FALSE(t.Step(l, 20'000).equip);
    CHECK_FALSE(t.Step(l, 20'000 + Hand::kLookMs).equip);
    CHECK_FALSE(t.Busy());  // looked at once
    l.pouch = 1;
    CHECK_FALSE(t.Step(l, 30'000).equip);
}

TEST_CASE("ganon sword: a save made while it was gone: its load puts it back in the hand") {
    Hand h;
    h.Load(true, 1'000);
    Hand::Look l{false, true, "", "", 1};
    CHECK_FALSE(h.Step(l, 1'000).equip);  // (the world before the load)
    CHECK(h.Loading());
    CHECK(h.Busy());
    l.ready = false;
    CHECK_FALSE(h.Step(l, 2'000).equip);
    l.ready = true;
    CHECK_FALSE(h.Loading());
    CHECK_FALSE(h.Step(l, 3'000).equip);
    auto did = h.Step(l, 3'000 + Hand::kLookMs);
    CHECK(did.equip);
    CHECK(did.flag == kMaster);
    l.flag = l.body = kMaster;
    CHECK_FALSE(h.Step(l, 8'000).equip);
    CHECK_FALSE(h.Busy());

    for (const std::string_view held : {std::string_view("Weapon_Sword_Biggoron"), kMaster}) {  // nothing to mend
        Hand fine;
        fine.Load(true, 500);
        l = {false, false, held, held, 1};
        CHECK_FALSE(fine.Step(l, 1'000).equip);
        l.ready = true;
        (void)fine.Step(l, 2'000);
        did = fine.Step(l, 2'000 + Hand::kLookMs);
        CHECK_FALSE(did.equip);
        CHECK_FALSE(did.flag);
        CHECK_FALSE(fine.Busy());
    }
}

TEST_CASE("ganon sword: a load into his first half: no sword, though the group's count says the pouch has one") {
    Hand h;
    h.Load(true, 1'000);
    Hand::Look l{false, false, "", "", 1};
    CHECK_FALSE(h.Step(l, 2'000).equip);
    l.ready = true;
    CHECK_FALSE(h.Step(l, 3'000).equip);
    l.first_body = true;  // (known a little later than our Link)
    CHECK_FALSE(h.Step(l, 3'000 + Hand::kLookMs).equip);
    CHECK_FALSE(h.Busy());
    l.first_body = false;
    CHECK_FALSE(h.Step(l, 20'000).equip);
}

TEST_CASE("ganon sword: a load's start: nothing is taken in the old world, and a load that never came ends by itself") {
    Hand h;
    h.Load(false, 1'000);
    const Hand::Look l{true, true, kMaster, kMaster, 1};
    CHECK_FALSE(h.Step(l, 2'000).remove);
    CHECK(h.Loading());
    CHECK(h.Step(l, 1'000 + Hand::kLoadMs).remove);
}
