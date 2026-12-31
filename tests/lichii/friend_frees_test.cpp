// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_friend_frees.h"

using namespace CoopFriendFrees;

namespace {

constexpr std::uint64_t kT = 10'000;

Holder Like(std::uint64_t a, bool rides) {
    Holder h{a, a + 1, {0, 0, 0}, 8, false, false, true, 0};
    h.like = true;
    h.rides = rides;
    return h;
}

Holder ReDead(std::uint64_t a, float x, std::int32_t life = 8) { return {a, a + 1, {x, 0, 0}, life, true, false, true, 1}; }

}  // namespace

TEST_CASE("friend frees: a hit on the one that screamed wakes our Link, and no freeze takes for 5 s") {
    Rescue r;
    std::vector<Holder> all{ReDead(0x10, 2), ReDead(0x20, 4)};
    all[1].shouting = true;
    all[1].ours = false;  // another player's game runs it: its copy's life says it
    const Point link{};
    CHECK_FALSE(r.Walk(true, all, link, true, kT).wake);
    all[0].life = 1;  // not the one that screamed
    CHECK_FALSE(r.Walk(true, all, link, true, kT + 100).wake);
    all[1].life = 6;
    const auto did = r.Walk(true, all, link, true, kT + 200);
    CHECK(did.wake);
    CHECK(did.freed_by == 0x20);
    CHECK_FALSE(r.Walk(true, all, link, true, kT + 216).wake);
    CHECK(r.Walk(true, all, link, true, kT + 200 + kAgainMs).wake);  // the game was busy: again
    CHECK(r.Skips(kFrozen, kT + 200 + kMercyMs - 1));
    CHECK_FALSE(r.Skips(kFrozen, kT + 200 + kMercyMs));
    CHECK_FALSE(r.Skips(40, kT + 300));
}

TEST_CASE("friend frees: a Like Like lets go of the Link that rides it, with the option off too") {
    for (const bool on : {false, true}) {
        CAPTURE(on);
        Rescue r;
        std::vector<Holder> all{Like(0x30, false)};
        (void)r.Walk(on, all, Point{}, false, kT);
        r.Hit(0x30, 2, kT);  // it holds nobody
        CHECK(r.Walk(on, all, Point{}, false, kT + 16).let_go == 0);
        all[0].rides = true;
        (void)r.Walk(on, all, Point{}, false, kT + 32);
        CHECK(r.Grabs(0x30));
        r.Hit(0x30, 2, kT + 40);
        const auto did = r.Walk(on, all, Point{}, false, kT + 48);
        CHECK(did.let_go == 0x30);
        CHECK(did.by == 2);
        CHECK(did.ended == 0);
        CHECK(r.On(0x31, kGrab, kGrab, kT + 49) == Ask::wait);  // its AI asks again at once: no new catch
        CHECK(r.On(0x31, kGrab, 1, kT + 100) == Ask::busy);  // no new catch for 5 s
        all[0].rides = false;
        const auto after = r.Walk(on, all, Point{}, false, kT + 200);
        CHECK(after.ended == 0x30);
        CHECK(after.by == 2);
        CHECK(r.Walk(on, all, Point{}, false, kT + 216).ended == 0);  // once
        CHECK(r.On(0x31, kGrab, 1, kT + 40 + kMercyMs) == Ask::leave);
    }
}

TEST_CASE("friend frees: one that still holds when the 5 s are over is said once") {
    Rescue r;
    std::vector<Holder> all{Like(0x30, true)};
    (void)r.Walk(false, all, Point{}, false, kT);
    r.Hit(0x30, 3, kT);
    CHECK(r.Walk(false, all, Point{}, false, kT + 16).let_go == 0x30);
    CHECK(r.Walk(false, all, Point{}, false, kT + 1000).kept == 0);
    CHECK(r.Walk(false, all, Point{}, false, kT + kMercyMs).kept == 0x30);
    CHECK(r.Walk(false, all, Point{}, false, kT + kMercyMs + 16).kept == 0);
}

TEST_CASE("friend frees: a hit on the one that grabs our Link ends the grab, and none grabs for 5 s") {
    Rescue r;
    std::vector<Holder> all{ReDead(0x10, 1), ReDead(0x20, 2)};
    all[0].verb = kGrab;
    (void)r.Walk(true, all, Point{}, false, kT);
    CHECK(r.Grabs(0x10));
    CHECK_FALSE(r.Grabs(0x20));
    r.Hit(0x20, 2, kT);  // it holds nobody
    CHECK(r.On(0x11, kGrab, kGrab, kT) == Ask::leave);
    r.Hit(0x10, 2, kT);
    CHECK(r.Walk(true, all, Point{}, false, kT + 16).let_go == 0x10);
    CHECK(r.On(0x11, kGrab, kGrab, kT + 16) == Ask::wait);  // at once: that ask would be a new catch
    CHECK(r.On(0x11, kGrab, kGrab, kT + kLetGoMs) == Ask::wait);
    CHECK(r.On(0x21, kGrab, 1, kT + 1000) == Ask::busy);
    CHECK(r.On(0x21, 1, 1, kT + 1000) == Ask::leave);
    r.Hit(0x10, 2, kT + 4000);  // no longer for more hits
    CHECK(r.On(0x21, kGrab, 1, kT + kMercyMs) == Ask::leave);
}

TEST_CASE("friend frees: off, down or too far away: nothing, and it is over when that comes midway") {
    for (const bool on : {false, true}) {
        CAPTURE(on);
        Rescue r;
        std::vector<Holder> all{ReDead(0x10, on ? kScreamM + 1 : 1.0f)};
        all[0].verb = kGrab;
        (void)r.Walk(on, all, Point{}, true, kT);
        all[0].life = 1;
        CHECK_FALSE(r.Walk(on, all, Point{}, true, kT + 100).wake);
        r.Hit(0x10, 2, kT + 100);
        CHECK(r.On(0x11, kGrab, 1, kT + 200) == Ask::leave);
    }
    Rescue r;
    std::vector<Holder> all{ReDead(0x10, 1)};
    (void)r.Walk(true, all, Point{}, true, kT);
    all[0].life = 0;  // killed: it frees him too
    CHECK(r.Walk(true, all, Point{}, true, kT + 100).wake);
    (void)r.Walk(true, all, std::nullopt, false, kT + 200);
    CHECK_FALSE(r.Skips(kFrozen, kT + 300));
}

TEST_CASE("friend frees: whom it is for") {
    CHECK(Screams("Enemy_Gibdo"));
    CHECK(Holds("Enemy_DeadHand_Hand"));
    CHECK(Holds("Enemy_LikeLike"));
    CHECK_FALSE(Screams("Enemy_LikeLike"));
    CHECK_FALSE(Screams("Enemy_DeadHand_Hand"));
    CHECK_FALSE(Holds("Enemy_DeadHand"));
    CHECK_FALSE(Holds("Enemy_ReDead_Dictionary"));
}
