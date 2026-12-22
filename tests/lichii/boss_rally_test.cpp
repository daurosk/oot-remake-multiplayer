// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (coop_boss_rally.h).
#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>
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

TEST_CASE("boss rally P-C: a flying ball locks slot 0, a return waits for its next pick, then the reflect may go") {
    Rally r;
    // Not locked yet: Steer's own pick is the target.
    CHECK_FALSE(r.See(kBoss, 1000).locked);
    r.Aimed(kBoss, 2, 1000);
    CHECK(r.TakePicked().empty());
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
    // P2 returns it: waits for the next pick.
    CHECK(r.Returned(kBoss, 2, 1500));
    f = r.See(kBoss, 1510);
    CHECK(f.locked);
    CHECK_FALSE(f.fresh);
    REQUIRE(f.returner);
    CHECK(*f.returner == 2);
    r.Aimed(kBoss, 3, 1510);  // Steer put P3 in slot 0
    const auto picked = r.TakePicked();
    REQUIRE(picked.size() == 1);
    CHECK(picked[0] == kBoss);
    f = r.See(kBoss, 1520);
    CHECK_FALSE(f.returner);
    CHECK(*f.target == 3);
    // No ball seen for kLockKeepMs: unlocked.
    CHECK_FALSE(r.See(kBoss, 1500 + CoopBossRally::kLockKeepMs).locked);
    CHECK_FALSE(r.Target(kBoss, 1500 + CoopBossRally::kLockKeepMs));
    // A boss Steer does not steer: no next pick comes.
    CHECK_FALSE(r.Returned("Enemy_DungeonBoss_Other", 2, 1600));
}
