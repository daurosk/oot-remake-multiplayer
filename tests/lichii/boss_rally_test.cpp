// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (coop_boss_rally.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_boss_aim.h"
#include "coop_boss_rally.h"

using CoopBossRally::FirstPick;
using CoopBossRally::NextPick;
using CoopBossRally::Rally;

namespace {
constexpr std::string_view kBoss = "Enemy_DungeonBoss_Ganondorf";
}  // namespace

TEST_CASE("boss rally P-C: the next pick is any fit player with the same chance, the returner too") {
    // Our Link (0), P2 and P3, P2 returns: each number picks one of the three in turn.
    const std::vector<std::uint8_t> three{0, 2, 3};
    int picked[4]{};
    for (std::uint32_t random = 0; random < 30; ++random) {
        ++picked[NextPick(three, 2, random)];
    }
    CHECK(picked[0] == 10);
    CHECK(picked[1] == 0);
    CHECK(picked[2] == 10);
    CHECK(picked[3] == 10);
    // Solo: our Link. Nobody fits: the returner.
    CHECK(NextPick(std::vector<std::uint8_t>{0}, 0, 7) == 0);
    CHECK(NextPick(std::vector<std::uint8_t>{}, 2, 7) == 2);
}

TEST_CASE("boss rally P-C: a volley's first ball goes at a random player, kept until a ball or an attack ends") {
    FirstPick p;
    const std::vector<std::uint8_t> three{0, 2, 3};
    CHECK(p.Of(1, three, false, 1) == 2);
    CHECK(p.Of(1, three, true, 2) == 2);   // kept into and through its attack
    CHECK(p.Of(1, three, false, 2) == 3);  // the attack ended: anew
    CHECK(p.Of(1, three, false, 0) == 3);
    p.Ball(1);
    CHECK(p.Of(1, three, false, 0) == 0);  // a ball flew: anew
    CHECK(p.Of(1, std::vector<std::uint8_t>{2, 3}, true, 1) == 3);  // our Link went down
    CHECK_FALSE(p.Of(1, std::vector<std::uint8_t>{}, true, 1));
    // The boss goes at that pick before its last hitter and the nearest.
    CoopBossAim::Policy policy;
    const std::vector<CoopBossAim::Candidate> at{{0, {5.0f, 0.0f, 0.0f}, true}, {2, {30.0f, 0.0f, 0.0f}, true}};
    CoopBossAim::Mood mood;
    mood.hitter = 0;
    mood.volley = 2;
    const auto pick = policy.Choose(1, {}, at, mood);
    REQUIRE(pick);
    CHECK(pick->player == 2);
}

TEST_CASE("boss rally P-C: a close player keeps the pick from a random pick farther off, hit or not") {
    const std::vector<CoopBossAim::Candidate> at{{0, {2.0f, 0.0f, 0.0f}, true}, {2, {10.0f, 0.0f, 0.0f}, true}};
    for (const bool hit : {false, true}) {
        CoopBossAim::Policy policy;
        CoopBossAim::Mood mood;
        mood.volley = 2;
        if (hit) mood.hitter = 2;
        for (int frame = 0; frame < 4; ++frame) {
            const auto pick = policy.Choose(1, {}, at, mood);
            REQUIRE(pick);
            CHECK(pick->player == 0);
            CHECK(pick->changed == (frame == 0));
        }
        // A step past 3 m keeps it (no trade at the edge); past 5 m the random pick has it.
        auto off = at;
        off[0].at[0] = 4.0f;
        const auto step = policy.Choose(1, {}, off, mood);
        REQUIRE(step);
        CHECK(step->player == 0);
        off[0].at[0] = 5.5f;
        const auto pick = policy.Choose(1, {}, off, mood);
        REQUIRE(pick);
        CHECK(pick->player == 2);
    }
    // A random pick outside the boss's area (another room of the castle) is not gone at.
    CoopBossAim::Policy policy;
    CoopBossAim::Mood mood;
    mood.volley = 2;
    const std::vector<CoopBossAim::Candidate> far{{0, {5.0f, 0.0f, 0.0f}, true}, {2, {50.0f, 0.0f, 0.0f}, true}};
    const auto pick = policy.Choose(1, {}, far, mood);
    REQUIRE(pick);
    CHECK(pick->player == 0);
}

TEST_CASE("boss rally P-C: a flying ball locks slot 0, a returned one gets its next pick") {
    Rally r;
    // Not locked yet: Steer's own pick is the target.
    CHECK_FALSE(r.See(kBoss, 1000).locked);
    r.Aimed(kBoss, 2, 1000);
    // The ball flies (its maker is the boss's name or its start).
    const std::vector<std::string_view> makers{"Enemy_DungeonBoss_Ganondorf"};
    r.Balls(makers, 1100);
    auto f = r.See(kBoss, 1100);
    CHECK(f.locked);
    CHECK(f.fresh);
    REQUIRE(f.target);
    CHECK(*f.target == 2);
    CHECK_FALSE(f.returner);
    CHECK(r.Target(kBoss, 1100) == std::optional<std::uint8_t>(2));
    // P2 returns it: the next pick once it flies back.
    CHECK(r.Returned(kBoss, 2, 1500));
    r.Flight(makers[0], true, 1505);
    f = r.See(kBoss, 1510);
    CHECK(f.locked);
    CHECK_FALSE(f.fresh);
    REQUIRE(f.returner);
    CHECK(*f.returner == 2);
    r.Aimed(kBoss, 3, 1510);  // Steer put P3 in slot 0
    f = r.See(kBoss, 1520);
    CHECK_FALSE(f.returner);
    CHECK(*f.target == 3);
    // No ball seen for kLockKeepMs: unlocked.
    CHECK_FALSE(r.See(kBoss, 1500 + CoopBossRally::kLockKeepMs).locked);
    CHECK_FALSE(r.Target(kBoss, 1500 + CoopBossRally::kLockKeepMs));
    // A boss Steer does not steer: no next pick comes.
    CHECK_FALSE(r.Returned("Enemy_DungeonBoss_Other", 2, 1600));
}

// fix-ganondorf-ball-far-0153: slot 0 set to the next player while the ball still flew out cancelled his parry whenever
// that player stood more than 15 degrees off the ball, so it flew on into him and stunned him.
TEST_CASE("fix-ganondorf-ball-far-0153: slot 0 stays at the ball's player until the ball flies back") {
    const std::string_view maker = "Enemy_DungeonBoss_Ganondorf";
    const std::vector<std::string_view> makers{maker};
    Rally r;
    r.See(kBoss, 1000);
    r.Aimed(kBoss, 2, 1000);
    r.Balls(makers, 1100);
    r.Flight(maker, false, 1100);
    r.See(kBoss, 1100);
    REQUIRE(r.Returned(kBoss, 2, 1500));
    // The reflect is asked, the ball still flies out here.
    auto f = r.See(kBoss, 1510);
    CHECK(f.locked);
    CHECK_FALSE(f.returner);
    CHECK(f.target == std::optional<std::uint8_t>(2));
    r.Balls(makers, 1540);
    r.Flight(maker, false, 1540);
    CHECK_FALSE(r.See(kBoss, 1541).returner);
    SUBCASE("it flies back: the next pick may go") {
        r.Balls(makers, 1570);
        r.Flight(maker, true, 1570);
        CHECK(r.See(kBoss, 1571).returner == std::optional<std::uint8_t>(2));
        r.Aimed(kBoss, 3, 1571);
        CHECK_FALSE(r.See(kBoss, 1580).returner);
        CHECK(r.Target(kBoss, 1580) == std::optional<std::uint8_t>(3));
        // His parry, then P3's return: again only once it flies back.
        r.Balls(makers, 2000);
        r.Flight(maker, false, 2000);
        REQUIRE(r.Returned(kBoss, 3, 2500));
        CHECK_FALSE(r.See(kBoss, 2510).returner);
    }
    SUBCASE("he shot it again before the pick: it flies at the same player, so nobody else is picked") {
        r.Balls(makers, 1570);
        r.Flight(maker, true, 1570);
        r.Balls(makers, 1600);
        r.Flight(maker, false, 1600);
        const auto again = r.See(kBoss, 1601);
        CHECK_FALSE(again.returner);
        CHECK(again.target == std::optional<std::uint8_t>(2));
    }
    SUBCASE("the ball is gone: the next pick may go, there is no parry to cancel") {
        CHECK(r.See(kBoss, 1541 + CoopBossRally::kBallGoneMs).returner == std::optional<std::uint8_t>(2));
    }
}

TEST_CASE("fix-ganondorf-ball-far-0153: a rally ball that stays in one state is said once") {
    using CoopBossRally::BallAge;
    BallAge age;
    const auto at = [](std::int32_t state, float x) { return std::vector<BallAge::Ball>{{0x10, {x, 0.0f, 0.0f}, state}}; };
    CHECK(age.See(at(1, 0.0f), 1000).empty());
    CHECK(age.See(at(2, 0.0f), 5000).empty());  // shot: a new state, counted anew
    CHECK(age.See(at(2, 1.0f), 4999 + BallAge::kOldMs).empty());
    const auto old = age.See(at(2, 3.0f), 5000 + BallAge::kOldMs);
    REQUIRE(old.size() == 1);
    CHECK(old[0].actor == 0x10);
    CHECK(old[0].state == 2);
    CHECK(old[0].ms == BallAge::kOldMs);
    CHECK(old[0].moved == doctest::Approx(3.0f));
    CHECK(age.See(at(2, 3.0f), 6000 + BallAge::kOldMs).empty());
    // Asleep in the game's pool: never said.
    CHECK(age.See(at(0, 3.0f), 20'000).empty());
    CHECK(age.See(at(0, 3.0f), 90'000).empty());
}

TEST_CASE("boss rally: the final volley waits for every player, one goes down in it") {
    using Players = std::vector<std::uint8_t>;
    const Players three{0, 2, 3};
    Rally r;
    r.See(kBoss, 1000);
    r.Fit(kBoss, three);
    // More than a quarter of his life: any player, and every return reaches him.
    r.Life(kBoss, 26, 100);
    CHECK_FALSE(r.Hold(kBoss, 2, 1000));
    CHECK(r.Returned(kBoss, 2, 1000));
    CHECK(r.StillToReturn(kBoss, three, 1000) == three);
    // A quarter: the final volley. Only its own returns count; our Link last.
    r.Life(kBoss, 25, 100);
    CHECK(r.StillToReturn(kBoss, three, 1100) == Players{2, 3});
    CHECK(r.Hold(kBoss, 2, 1100));
    CHECK(r.Returned(kBoss, 2, 1100));
    CHECK(r.StillToReturn(kBoss, three, 1110) == Players{3});
    CHECK(r.Hold(kBoss, 2, 1110));  // (he sends another one back: still held)
    // Our Link hits P3's ball: held too.
    CHECK(r.Hold(kBoss, 0, 1110));
    // P3 goes down (or leaves): only our Link is left, so his return reaches the boss.
    r.Fit(kBoss, Players{0, 2});
    CHECK(r.StillToReturn(kBoss, Players{0, 2}, 1120) == Players{0});
    CHECK_FALSE(r.Hold(kBoss, 0, 1120));
    // P3 up again: counts again. A miss keeps the count.
    r.Fit(kBoss, three);
    CHECK(r.Hold(kBoss, 0, 1130));
    CHECK_FALSE(r.See(kBoss, 1130 + CoopBossRally::kLockKeepMs).locked);
    CHECK(r.StillToReturn(kBoss, three, 2700) == Players{3});
    CHECK(r.Returned(kBoss, 0, 2700));
    CHECK_FALSE(r.Hold(kBoss, 3, 2710));  // the last one
    CHECK(r.Returned(kBoss, 3, 2710));
    CHECK_FALSE(r.Hold(kBoss, 2, 2720));  // all have: every return reaches him, any player is picked
    CHECK(r.StillToReturn(kBoss, three, 2720) == three);
    // He goes down and lives: the next volley is a final one again, counted anew.
    r.Down(kBoss);
    CHECK(r.Hold(kBoss, 3, 2730));
    // Alone: nothing is held.
    r.Fit(kBoss, Players{0});
    CHECK_FALSE(r.Hold(kBoss, 0, 2740));
    CHECK(r.StillToReturn(kBoss, Players{0}, 2740) == Players{0});
}

TEST_CASE("boss rally: a hand-over in the final volley keeps who has returned a ball") {
    using Players = std::vector<std::uint8_t>;
    Rally old_owner;  // P1's game
    old_owner.See(kBoss, 1000);
    old_owner.Life(kBoss, 20, 100);
    CHECK_FALSE(old_owner.DoneMask(kBoss, 1));
    old_owner.Returned(kBoss, 0, 1000);
    old_owner.Returned(kBoss, 3, 1100);
    const auto mask = old_owner.DoneMask(kBoss, 1);
    REQUIRE(mask);
    CHECK(*mask == 0b101);
    Rally next;  // P3's game: its own Link is 0 there
    next.Handed(kBoss, *mask, 3, 8900);
    next.See(kBoss, 9000);
    next.Life(kBoss, 20, 100);
    next.Fit(kBoss, Players{0, 1, 2});
    CHECK(next.StillToReturn(kBoss, Players{0, 1, 2}, 9000) == Players{2});
    CHECK(next.Hold(kBoss, 0, 9000));
    CHECK_FALSE(next.Hold(kBoss, 2, 9000));
    CHECK(next.DoneMask(kBoss, 3) == mask);
    next.Handed(kBoss, 0, 3, 9100);  // (the owner's count is empty again)
    CHECK_FALSE(next.DoneMask(kBoss, 3));
}

TEST_CASE("boss rally: a Villain is never the ball's target and never waited for, our own Link too") {
    using Players = std::vector<std::uint8_t>;
    using CoopBossAim::Candidate;
    const auto fit = [](const std::vector<Candidate>& at) {
        Players out;
        for (const Candidate& c : at) {
            if (c.ok) out.push_back(c.player);
        }
        return out;
    };
    for (const std::uint8_t villain : {std::uint8_t{0}, std::uint8_t{2}}) {
        CAPTURE(villain);
        const std::uint8_t hero = villain == 0 ? 2 : 0;
        std::vector<Candidate> at{{0, {9.0f, 0.0f, 0.0f}, true}, {2, {9.0f, 0.0f, 0.0f}, true}, {3, {8.0f, 0.0f, 0.0f}, true}};
        at[villain == 0 ? 0 : 1].at = {1.0f, 0.0f, 0.0f};  // the Villain stands at the boss
        CoopBossAim::FilterVillains(at, 1u << villain);
        CHECK(fit(at) == (villain == 0 ? Players{2, 3} : Players{0, 3}));
        // Not by being close, nor as the last hitter.
        CoopBossAim::Policy policy;
        CoopBossAim::Mood mood;
        mood.hitter = villain;
        const auto pick = policy.Choose(1, {}, at, mood);
        REQUIRE(pick);
        CHECK(pick->player != villain);
        // The final volley: both Heroes have returned one, so the last return is not held for the Villain.
        Rally r;
        r.See(kBoss, 1000);
        r.Life(kBoss, 25, 100);
        r.Fit(kBoss, fit(at));
        CHECK(r.Hold(kBoss, 3, 1000));
        CHECK(r.Returned(kBoss, 3, 1000));
        CHECK_FALSE(r.Hold(kBoss, hero, 1010));
    }
    // Only a Villain is here: nobody is picked.
    std::vector<Candidate> alone{{0, {1.0f, 0.0f, 0.0f}, true}};
    CoopBossAim::FilterVillains(alone, 1u);
    CHECK_FALSE(CoopBossAim::Policy{}.Choose(1, {}, alone));
}

TEST_CASE("boss rally: in the final volley a close player who has returned a ball does not take the pick") {
    const std::vector<CoopBossAim::Candidate> at{{2, {1.0f, 0.0f, 0.0f}, true}, {3, {20.0f, 0.0f, 0.0f}, true}};
    CoopBossAim::Mood mood;
    mood.volley = 3;
    // An ordinary volley: the close one takes it, as before.
    CoopBossAim::Policy ordinary;
    auto pick = ordinary.Choose(1, {}, at, mood);
    REQUIRE(pick);
    CHECK(pick->player == 2);
    // The final one, P2 has returned his: P3 gets the ball.
    mood.not_close = 1u << 2;
    CoopBossAim::Policy last;
    pick = last.Choose(1, {}, at, mood);
    REQUIRE(pick);
    CHECK(pick->player == 3);
    // The same when P2 already had the pick: it does not stay with them (the close player keeps it only while waited for).
    pick = ordinary.Choose(1, {}, at, mood);
    REQUIRE(pick);
    CHECK(pick->player == 3);
    // Stunned (no ball): the nearest, as before.
    mood.stunned = true;
    pick = last.Choose(1, {}, at, mood);
    REQUIRE(pick);
    CHECK(pick->player == 2);
}

TEST_CASE("boss rally: a held return the game did not end is not counted") {
    using Players = std::vector<std::uint8_t>;
    const Players two{0, 2};
    Rally r;
    r.See(kBoss, 1000);
    r.Fit(kBoss, two);
    r.Life(kBoss, 25, 100);
    CHECK(r.Returned(kBoss, 2, 1000));
    CHECK_FALSE(r.Hold(kBoss, 0, 1010));
    r.NotHeld(kBoss, 2);
    CHECK(r.Hold(kBoss, 0, 1020));  // P2 is missing again: our Link's return does not bring him down
    CHECK(r.StillToReturn(kBoss, two, 1020) == Players{2});
    // An earlier ball of P2's that did end still counts.
    CHECK(r.Returned(kBoss, 2, 1100));
    CHECK(r.Returned(kBoss, 2, 1200));
    r.NotHeld(kBoss, 2);
    CHECK_FALSE(r.Hold(kBoss, 0, 1210));
}

TEST_CASE("boss rally: the final volley does not wait forever for a player who is up and never returns a ball") {
    using Players = std::vector<std::uint8_t>;
    using CoopBossRally::kWaitForOthersMs;
    const Players three{0, 2, 3};
    Rally r;
    r.See(kBoss, 1000);
    r.Fit(kBoss, three);
    r.Life(kBoss, 20, 100);
    CHECK(r.Hold(kBoss, 2, 1000));
    r.Returned(kBoss, 2, 1000);
    // Our Link's, late: a new one counted, so P3 gets the whole wait again.
    const std::uint64_t second = 1000 + kWaitForOthersMs;
    r.See(kBoss, second);
    CHECK(r.Hold(kBoss, 0, second));
    r.Returned(kBoss, 0, second);
    // P2 again: held, and no new wait.
    r.See(kBoss, second + 9000);
    CHECK(r.Hold(kBoss, 2, second + 9000));
    r.Returned(kBoss, 2, second + 9000);
    CHECK(r.StillToReturn(kBoss, three, second + kWaitForOthersMs) == Players{3});
    // P3 stands idle: the next return reaches him, and any player is aimed at again.
    const std::uint64_t over = second + kWaitForOthersMs + 1;
    r.See(kBoss, over);
    CHECK_FALSE(r.Hold(kBoss, 2, over));
    CHECK(r.StillToReturn(kBoss, three, over) == three);
    // He goes down and lives: a new final volley, with its own wait.
    r.Down(kBoss);
    CHECK(r.Hold(kBoss, 2, over));

    // A copy hears the same count on every sample: the wait runs from the first time, and a new player renews it.
    Rally next;
    next.Handed(kBoss, 0b010, 1, 1000);
    next.Handed(kBoss, 0b010, 1, 30'000);
    next.See(kBoss, over);
    next.Fit(kBoss, three);
    next.Life(kBoss, 20, 100);
    CHECK_FALSE(next.Hold(kBoss, 2, over));
    next.Handed(kBoss, 0b011, 1, over);
    CHECK(next.Hold(kBoss, 2, over));
}

// fix-phantom-ganon-rally-0152: a ball sent back by a player who does not own him puts him down.
TEST_CASE("boss rally: the ball our Link sent back is our hit on him, another player's is not") {
    constexpr std::uint64_t kHim = 0x1000, kBall = 0x2000, kArrow = 0x3000;
    CoopBossRally::OurReturns ours;
    CHECK_FALSE(ours.Hit(kHim, kBall, 100));  // no ball
    ours.Note(kBall, false, 1000);
    ours.Note(kBall, false, 3500);  // it flies for seconds, seen each walk
    for (const std::uint64_t attacker : {std::uint64_t{0}, kHim, kBall}) {
        CHECK(ours.Hit(kHim, attacker, 3600));
    }
    CHECK_FALSE(ours.Hit(kHim, kArrow, 3600));
    CHECK_FALSE(ours.Hit(kHim, kBall, 3500 + CoopBossRally::OurReturns::kKeepMs + 1));
    // The owner's reflect made here: not ours; but after our own return it stays ours.
    CoopBossRally::OurReturns theirs;
    theirs.Note(kBall, true, 1000);
    CHECK_FALSE(theirs.Hit(kHim, kBall, 1000));
    theirs.Note(kBall, false, 1400);  // (he sent it on, and our Link sent it back)
    theirs.Note(kBall, true, 1500);
    CHECK(theirs.Ours(kBall));
    CHECK(theirs.Hit(kHim, kBall, 2450));
}

// fix-shield-nut-r3-0152 (lane i856, A 15700-15745): the scrub's old owner said the returner's hit a second time.
TEST_CASE("boss rally: a ball another player sent back stays theirs when its enemy changes owner in flight") {
    constexpr std::uint64_t kHim = 0x1000, kBall = 0x2000;
    CoopBossRally::OurReturns r;
    r.Note(kBall, true, 1000);
    for (std::uint64_t ms = 1033; ms < 3000; ms += 33) {
        r.Note(kBall, false, ms);  // the shooter table forgot who sent it (its role changed)
        CHECK_FALSE(r.Ours(kBall));
        CHECK_FALSE(r.Hit(kHim, kHim, ms));
        CHECK_FALSE(r.Hit(kHim, 0, ms));
    }
}

TEST_CASE("boss rally: a far hit while his ball flies is the ball's, a near one or a later one his own") {
    Rally r;
    CHECK_FALSE(r.BallHit(kBoss, 20.0f, 1000));
    r.See(kBoss, 1000);
    CHECK_FALSE(r.BallHit(kBoss, 20.0f, 1000));  // no ball yet
    const std::vector<std::string_view> makers{"Enemy_DungeonBoss_Ganondorf"};
    r.Balls(makers, 1000);
    CHECK(r.BallHit(kBoss, 20.0f, 1000 + CoopBossRally::kBallHitMs));
    CHECK_FALSE(r.BallHit(kBoss, 3.0f, 1100));
    CHECK_FALSE(r.BallHit(kBoss, 20.0f, 1001 + CoopBossRally::kBallHitMs));
}

TEST_CASE("boss rally: the final volley is off, so no ball is held") {
    CHECK_FALSE(CoopBossRally::FinalVolleyOn());
    Rally r;  // (the glue says no life then)
    r.See(kBoss, 1000);
    r.Fit(kBoss, {0, 1});
    r.Returned(kBoss, 1, 1000);
    CHECK_FALSE(r.Hold(kBoss, 1, 1000));
}

// fix-rally-ball-dies-on-copy-0152: the owner's ball burst on the returner's copy before the return could send it back.
TEST_CASE("boss rally: other players' bodies let a flying ball pass, and take hits again after it") {
    using CoopBossRally::BallPass;
    using Bodies = std::vector<std::pair<std::uint64_t, bool>>;
    BallPass pass;
    const std::array<float, 3> here{1.0f, 0.0f, 0.0f};
    const std::vector<BallPass::Body> shown{{0x10, here}, {0x20, here}, {0x10, here}, {0, here}};
    std::vector<std::uint64_t> gone;
    const auto known = [&gone](std::uint64_t a) { return std::find(gone.begin(), gone.end(), a) == gone.end(); };
    CHECK(pass.Bodies(shown, known, 1000) == Bodies{{0x10, false}, {0x20, false}});  // no ball
    const std::vector<std::array<float, 3>> ball{{0.0f, 0.0f, 0.0f}};
    pass.Balls(ball, 1000);
    CHECK(pass.Bodies(shown, known, 1010) == Bodies{{0x10, true}, {0x20, true}});
    // One is no longer shown while it is held: let go, not forgotten.
    const std::vector<BallPass::Body> one{{0x10, here}};
    CHECK(pass.Bodies(one, known, 1020) == Bodies{{0x10, true}, {0x20, false}});
    // The ball is over: all let go; one whose actor is gone is never named again.
    gone = {0x20};
    CHECK(pass.Bodies(one, known, 1000 + BallPass::kKeepMs + 1) == Bodies{{0x10, false}});
    CHECK(pass.Bodies({}, known, 1000 + BallPass::kListMs) == Bodies{{0x10, false}});
    CHECK(pass.Bodies({}, known, 1000 + BallPass::kListMs + 1).empty());
}

// fix-phantom-ball-wrong-player-0152: held from the charge on, the game took the ball's player out of the boss's
// target slot before the shot, so the ball flew at the boss owner's Link (4 of 4 in pg-f424b).
TEST_CASE("boss rally: a body lets the ball pass only while a shot ball is near it") {
    using CoopBossRally::BallPass;
    using Bodies = std::vector<std::pair<std::uint64_t, bool>>;
    BallPass pass;
    const auto known = [](std::uint64_t) { return true; };
    const std::vector<BallPass::Body> shown{{0x10, std::array<float, 3>{20.0f, 0.0f, 0.0f}},
                                            {0x20, std::array<float, 3>{0.0f, 0.0f, 30.0f}}};
    const auto shot = [](float x) { return std::vector<std::array<float, 3>>{{x, 0.0f, 0.0f}}; };
    // He charges it (the walk names no shot ball): nobody is held, so the player it is for stays his target.
    pass.Balls({}, 1000);
    CHECK(pass.Bodies(shown, known, 1000) == Bodies{{0x10, false}, {0x20, false}});
    CHECK_FALSE(CoopBossRally::PassHolds());
    // Shot, still far from both.
    pass.Balls(shot(0.0f), 1100);
    CHECK(pass.Bodies(shown, known, 1100) == Bodies{{0x10, false}, {0x20, false}});
    CHECK_FALSE(CoopBossRally::PassHolds());
    // Near the first one only.
    pass.Balls(shot(20.0f - BallPass::kNearM), 1200);
    CHECK(pass.Bodies(shown, known, 1200) == Bodies{{0x10, true}, {0x20, false}});
    CHECK(CoopBossRally::PassHolds());
    // Sent back (no shot ball named any more): held a moment longer, then let go, and Steer may set them again.
    pass.Balls({}, 1300);
    CHECK(pass.Bodies(shown, known, 1200 + BallPass::kKeepMs) == Bodies{{0x10, true}, {0x20, false}});
    CHECK(pass.Bodies(shown, known, 1201 + BallPass::kKeepMs) == Bodies{{0x10, false}, {0x20, false}});
    CHECK_FALSE(CoopBossRally::PassHolds());
    // It flew through and on: let go although a shot ball still flies.
    pass.Balls(shot(20.0f), 5000);
    CHECK(pass.Bodies(shown, known, 5000) == Bodies{{0x10, true}, {0x20, false}});
    pass.Balls(shot(20.0f + BallPass::kNearM + 1.0f), 5100);
    CHECK(pass.Bodies(shown, known, 5001 + BallPass::kKeepMs) == Bodies{{0x10, false}, {0x20, false}});
    // A body whose place is not read is held while any shot ball flies, as before.
    const std::vector<BallPass::Body> unread{{0x30, std::nullopt}};
    pass.Balls(shot(0.0f), 6000);
    CHECK(pass.Bodies(unread, known, 6000)[0] == std::pair<std::uint64_t, bool>{0x30, true});
    pass.Forget();
    CHECK_FALSE(CoopBossRally::PassHolds());
    // fix-ganondorf-ball-far-0153: the ball's own player, it waits before them: not held, the other one near it is.
    pass.Balls(shot(18.5f), 7000);
    const std::vector<BallPass::Body> aimed{{0x10, std::array<float, 3>{20.0f, 0.0f, 0.0f}, true},
                                            {0x20, std::array<float, 3>{20.0f, 0.0f, 1.0f}}};
    CHECK(pass.Bodies(aimed, known, 7000) == Bodies{{0x10, false}, {0x20, true}});
    // It is let go (their word came): held at once.
    const std::vector<BallPass::Body> through{{0x10, std::array<float, 3>{20.0f, 0.0f, 0.0f}}};
    CHECK(pass.Bodies(through, known, 7010) == Bodies{{0x10, true}, {0x20, false}});
}

// review-fix-phantom-ball-wrong-player-0152: slot 0 put back at a copy about to be deleted names nobody a moment later,
// and he never attacks again (coop_aim_leave.h).
TEST_CASE("boss rally: slot 0 is put back only to a ball's player who still fits") {
    using CoopBossRally::PutsBack;
    const std::vector<std::uint8_t> both{0, 2};
    const std::vector<std::uint8_t> only_us{0};
    Rally::Frame f;
    f.target = std::uint8_t{2};
    CHECK_FALSE(PutsBack(f, both, false));  // no ball flies
    f.locked = true;
    CHECK(PutsBack(f, both, false));
    CHECK_FALSE(PutsBack(f, both, true));      // a body is held: the game would take them out again
    CHECK_FALSE(PutsBack(f, only_us, false));  // down, gone, or their copy leaves
    f.returner = std::uint8_t{2};
    CHECK_FALSE(PutsBack(f, both, false));  // the next pick is set by the return
    f.returner.reset();
    f.target.reset();
    CHECK_FALSE(PutsBack(f, both, false));
}

// fix-phantom-ball-wrong-player-0152: 'never came near him' was said of a ball still on its way (games at 1/20 speed).
// fix-phantom-return-stall-0152: g5ae-pg B 62489-62497: the ball hit P2, then P2's swing touched it: said as a return.
TEST_CASE("boss rally: a ball that is over is not sent back by a swing that touches it") {
    using CoopBossRally::ReturnCounts;
    CHECK(ReturnCounts(true, 4, false));   // Reflected: the game's own word
    CHECK(ReturnCounts(true, 4, true));
    CHECK(ReturnCounts(true, 2, true));    // still flying, our Link's hit in its list: Reflected within the frame
    CHECK_FALSE(ReturnCounts(true, 2, false));
    CHECK_FALSE(ReturnCounts(true, 0, true));  // asleep: it hit our Link first
    CHECK_FALSE(ReturnCounts(true, 1, true));  // charged at his hand
    CHECK_FALSE(ReturnCounts(true, 3, true));
    CHECK_FALSE(ReturnCounts(true, 5, true));
    CHECK(ReturnCounts(false, 0, true));   // state not read: the hit list alone, as before
    CHECK_FALSE(ReturnCounts(false, 0, false));
}

TEST_CASE("boss rally: a returned ball that still comes nearer to him is never counted as lost") {
    using CoopBossRally::ReturnWatch;
    constexpr std::uint64_t kHim = 0x1000, kBall = 0x2000;
    const auto place = [](std::uint64_t) { return std::optional(std::array<float, 3>{0.0f, 0.0f, 0.0f}); };
    const auto at = [](float metres) { return std::vector<ReturnWatch::Ball>{{kBall, {metres, 0.0f, 0.0f}}}; };
    ReturnWatch w;
    w.Applied(kHim, 1, kBall, 1000);
    std::uint64_t now = 1000;
    for (float m = 14.5f; m > ReturnWatch::kReachM + 1.0f; m -= 1.0f) {  // a metre every 3 s
        now += 3000;
        CHECK(w.See(at(m), place, now).empty());
    }
    SUBCASE("it reaches him") {
        const auto due = w.See(at(ReturnWatch::kReachM), place, now + 3000);
        REQUIRE(due.size() == 1);
        CHECK(due[0].reached);
    }
    SUBCASE("it stops coming nearer: lost after the wait") {
        CHECK(w.See(at(8.4f), place, now + ReturnWatch::kGiveUpMs).empty());
        const auto due = w.See(at(8.4f), place, now + ReturnWatch::kGiveUpMs + 1);
        REQUIRE(due.size() == 1);
        CHECK_FALSE(due[0].reached);
    }
}

TEST_CASE("boss rally: a returned ball that never reaches him still counts, one that does is the game's own") {
    using CoopBossRally::ReturnWatch;
    constexpr std::uint64_t kHim = 0x1000, kBall = 0x2000;
    bool here = true;
    const auto place = [&here](std::uint64_t) {
        return here ? std::optional(std::array<float, 3>{0.0f, 0.0f, 0.0f}) : std::nullopt;
    };
    const auto at = [](float metres) { return std::vector<ReturnWatch::Ball>{{kBall, {metres, 0.0f, 0.0f}}}; };
    const std::vector<ReturnWatch::Ball> none;
    ReturnWatch w;
    CHECK(w.See(at(12.0f), place, 1000).empty());  // no return: a ball alone never makes him fall
    CHECK(w.See(none, place, 9000).empty());
    SUBCASE("it reaches him: nothing asked") {
        w.Applied(kHim, 2, kBall, 1000);
        CHECK(w.See(at(12.0f), place, 1050).empty());
        const auto reached = w.See(at(6.5f), place, 1500);  // (his own parry or fall is watched: Sync::BallReached)
        REQUIRE(reached.size() == 1);
        CHECK(reached[0].reached);
        CHECK(reached[0].from == 2);
        CHECK(w.See(none, place, 3000).empty());
        CHECK(w.TakeNotes().size() == 1);
    }
    SUBCASE("gone before the return came (lag), or its record empty: due once, when it would have reached him") {
        for (const std::uint64_t ball : {kBall, std::uint64_t{0}}) {
            w.Applied(kHim, 2, ball, 1000);
            CHECK(w.See(none, place, 1250).empty());
            CHECK(w.See(at(3.0f), place, 1500).empty());  // (his next ball: not this one)
            const auto due = w.See(none, place, 1000 + ReturnWatch::kFlightMs);
            REQUIRE(due.size() == 1);
            CHECK_FALSE(due[0].reached);
            CHECK(due[0].boss == kHim);
            CHECK(due[0].from == 2);
            CHECK(w.See(none, place, 4000).empty());
        }
    }
    SUBCASE("it ended on the way") {
        w.Applied(kHim, 3, kBall, 1000);
        CHECK(w.See(at(11.0f), place, 1050).empty());
        CHECK(w.See(none, place, 1100).empty());
        CHECK(w.See(none, place, 2100).size() == 1);
    }
    SUBCASE("sent back right in front of him: watched at once, it may end before it is seen nearer") {
        w.Applied(kHim, 3, kBall, 1000);
        const auto near = w.See(at(5.0f), place, 1050);
        REQUIRE(near.size() == 1);
        CHECK(near[0].reached);
    }
    SUBCASE("it flies on and never comes near him: lost, not forgotten") {
        w.Applied(kHim, 3, kBall, 1000);
        CHECK(w.See(at(20.0f), place, 1000 + ReturnWatch::kGiveUpMs).empty());
        const auto due = w.See(at(30.0f), place, 1001 + ReturnWatch::kGiveUpMs);
        REQUIRE(due.size() == 1);
        CHECK_FALSE(due[0].reached);
    }
    SUBCASE("he is gone: nothing") {
        w.Applied(kHim, 2, kBall, 1000);
        here = false;
        CHECK(w.See(none, place, 1100).empty());
        here = true;
        CHECK(w.See(none, place, 3000).empty());
    }
}

// fix-rally-ball-waits-for-player-0152: rc4 hand test, owner's log 12044-12056: P1's ball flew on through their figure
// (8 m a second here) and was over 20 ms before their return came.
TEST_CASE("fix-rally-ball-waits-for-player-0152: the ball for another player waits at their figure for their word") {
    using CoopBossRally::BallWait;
    constexpr std::uint64_t kBall = 0x2000;
    std::array<float, 3> stands{0.0f, 0.0f, 0.0f};  // P1's figure
    bool fit = true;
    const BallWait::Figure figure = [&](std::uint8_t n) {
        return fit && n == 1 ? std::optional(stands) : std::nullopt;
    };
    BallWait w;
    std::uint64_t now = 1000;
    float x = 12.0f;  // the game's own place of the ball: 8 m a second at P1, whatever it was before
    std::optional<std::uint8_t> player = 1;
    bool shot = true;
    std::uint64_t shown = 0;  // how late their game shows our boss
    const auto frame = [&] {
        const std::vector<BallWait::Ball> balls{{kBall, {x, 1.0f, 0.0f}, shot, player, shown}};
        const auto holds = w.See(balls, figure, now);
        now += 20;
        if (!holds.empty()) {
            REQUIRE(holds.size() == 1);
            CHECK(holds[0].actor == kBall);
            x = holds[0].at[0];  // (the setter puts it there; its speed goes on in the game's step)
        }
        x -= 0.16f;
        return !holds.empty();
    };
    const auto fly = [&] {  // -> how long until it waits
        const std::uint64_t from = now;
        while (!frame()) {
            REQUIRE(x > -3.0f);  // through the figure: the floor ends it there
        }
        return now - from;
    };
    SUBCASE("it waits before the figure, does not jump, and stands still until it is sent back") {
        const std::uint64_t flew = fly();
        CHECK(flew > 1100);
        CHECK(x > 0.9f);
        CHECK(x < 2.5f);
        const float at = x;
        for (int i = 0; i < 50; ++i) {  // a second late: still less than its flight
            REQUIRE(frame());
            CHECK(x == at);
            CHECK(w.Spares(1, now));  // its player's body need not let it pass
        }
        CHECK_FALSE(w.Spares(3, now));
        player = 3;  // whoever is picked next: this leg stays P1's, and P3 stands nowhere here
        CHECK(frame());
        shot = false;  // sent back: nothing holds it
        CHECK_FALSE(frame());
        CHECK(w.Spares(1, now));  // (the walk may still name it as shot)
        CHECK_FALSE(w.Spares(1, now + BallWait::kSpareMs + 1));
        CHECK(w.TakeNotes().size() == 1);
        // His parry: a new leg, at P1 again.
        shot = true;
        player = 1;
        x = 12.0f;
        CHECK(fly() > 1100);
    }
    SUBCASE("over in their game (hit or missed): it flies on at once, for good on this leg") {
        fly();
        CHECK(frame());
        w.Over(kBall);
        CHECK_FALSE(frame());
        CHECK_FALSE(w.Spares(1, now));  // it flies through them: the body lets it pass
        CHECK_FALSE(frame());
    }
    SUBCASE("fix-ganondorf-ball-far-0153: they walk at the waiting ball: it goes back before them, never into them") {
        fly();
        for (int i = 0; i < 40; ++i) {
            stands[0] += 0.1f;  // 5 m a second
            REQUIRE(frame());
            CHECK(x + 0.16f - stands[0] >= BallWait::kTouchM - 0.001f);
            CHECK(w.Spares(1, now));
        }
        while (stands[0] < 11.0f) {  // (always less than kTouchM a frame: they push it on, never step past it)
            stands[0] += 1.0f;
            REQUIRE(frame());
        }
        stands[0] = 11.9f;  // at the place it was shot from: no way back
        REQUIRE(frame());
        CHECK_FALSE(w.Spares(1, now));
    }
    SUBCASE("over there before it is here: no wait") {
        CHECK_FALSE(frame());
        w.Over(kBall);
        for (int i = 0; i < 100; ++i) {
            CHECK_FALSE(frame());
        }
    }
    SUBCASE("no word at all: it waits as long as it flew, no longer") {
        const std::uint64_t flew = fly();
        const std::uint64_t from = now;
        while (frame()) {
            REQUIRE(now - from <= flew + 40);
        }
        CHECK(now - from + 60 >= flew);
        CHECK_FALSE(frame());
    }
    SUBCASE("their game shoots it as late as it shows our boss: that long is waited on top (boss copies P4)") {
        shown = 300;
        const std::uint64_t flew = fly();
        const std::uint64_t from = now;
        while (frame()) {
            REQUIRE(now - from <= flew + shown + 40);
        }
        CHECK(now - from + 60 >= flew + shown);
    }
    SUBCASE("they go down, leave, or are gone while it waits") {
        fly();
        fit = false;
        CHECK_FALSE(frame());
        fit = true;
        CHECK_FALSE(frame());  // not caught again behind them
    }
    SUBCASE("they moved on: it waits where they stood as it was shot, before the floor there") {
        CHECK_FALSE(frame());
        stands = {0.0f, 0.0f, 9.0f};
        fly();
        CHECK(x > 0.9f);
    }
    SUBCASE("at our own Link, or a player this game does not wait for: the game's alone") {
        player.reset();
        for (int i = 0; i < 100; ++i) {
            CHECK_FALSE(frame());
        }
        CHECK(w.TakeNotes().empty());
    }
    SUBCASE("a fast ball at a slow frame rate is not missed") {
        CHECK_FALSE(frame());
        now += 480;
        x = 2.6f;  // 19 m/s, seen 10 times a second: the next look would be past the body
        CHECK(frame());
        CHECK(x > 0.7f);
    }
}

TEST_CASE("fix-rally-ball-waits-for-player-0152: only a player who is up and here is waited for") {
    CoopBossRally::Rally rally;
    constexpr std::string_view kHim = "Enemy_DungeonBoss_PhantomGanon";
    CHECK_FALSE(rally.StillFit(kHim, 2));
    rally.See(kHim, 1000);
    rally.Fit(kHim, {0, 2});
    CHECK(rally.StillFit(kHim, 2));
    CHECK_FALSE(rally.StillFit(kHim, 3));
    CHECK_FALSE(rally.StillFit(kHim, 0));  // our own Link: his ball is the game's alone
}

TEST_CASE("boss rally: the final volley waits for a player no ball can go at, close beside our own Link") {
    using Players = std::vector<std::uint8_t>;
    // We are player 1. Player 2 is up in his area, but stands beside our Link: no body of theirs to aim at.
    const Players fit{0};
    CHECK(CoopBossRally::WaitedFor(fit, 0b011, 1) == Players{0, 2});
    CHECK(CoopBossRally::WaitedFor(Players{0, 2}, 0b011, 1) == Players{0, 2});  // (both lists name them: once)
    CHECK(CoopBossRally::WaitedFor(fit, 0b001, 1) == Players{0});               // they went down or left
    CHECK(CoopBossRally::WaitedFor(Players{2}, 0b010, 1) == Players{2});        // our own Link is down
    Rally r;
    r.See(kBoss, 1000);
    r.Life(kBoss, 25, 100);
    r.Fit(kBoss, fit, CoopBossRally::WaitedFor(fit, 0b011, 1));
    // The ball goes at our Link, the only one it can go at; our return does not finish him before player 2 had theirs.
    CHECK(r.StillToReturn(kBoss, fit, 1100) == Players{0});
    CHECK_FALSE(r.StillFit(kBoss, 2));
    CHECK(r.Hold(kBoss, 0, 1100));
    CHECK(r.Returned(kBoss, 0, 1100));
    // Player 2 steps away: the next ball is theirs, and reaches him.
    const Players both{0, 2};
    r.Fit(kBoss, both, CoopBossRally::WaitedFor(both, 0b011, 1));
    CHECK(r.StillToReturn(kBoss, both, 1200) == Players{2});
    CHECK_FALSE(r.Hold(kBoss, 2, 1200));
    // They stay beside our Link and never return one: not for ever.
    r.Fit(kBoss, fit, CoopBossRally::WaitedFor(fit, 0b011, 1));
    CHECK(r.Hold(kBoss, 0, 1300));
    r.See(kBoss, 1100 + CoopBossRally::kWaitForOthersMs + 1);
    CHECK_FALSE(r.Hold(kBoss, 0, 1100 + CoopBossRally::kWaitForOthersMs + 1));
}
