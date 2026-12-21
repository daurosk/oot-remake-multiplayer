// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (coop_boss_rally.h).
#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_boss_rally.h"

using CoopBossRally::Fit;
using CoopBossRally::NextPick;
using CoopBossRally::Rally;

namespace {
constexpr std::string_view kBoss = "Enemy_DungeonBoss_Ganondorf";
Fit At(std::uint8_t player, float x) { return Fit{player, {x, 0.0f, 0.0f}}; }
}  // namespace

TEST_CASE("boss rally P-C: the next pick is the nearest other fit player within 20 m, else the returner") {
    const coop::protocol::Vec3 boss{0.0f, 0.0f, 0.0f};
    // Three players, P2 returns: the nearer of our Link (0, 12 m) and P3 (8 m); never P2 again.
    const std::vector<Fit> three{At(0, 12.0f), At(2, 1.0f), At(3, 8.0f)};
    CHECK(NextPick(boss, three, 2) == 3);
    CHECK(NextPick(boss, three, 3) == 2);
    // Nobody else within 20 m (P3 at 30 m, P4 past 40 m): the returner again.
    CHECK(NextPick(boss, std::vector<Fit>{At(2, 5.0f), At(3, 30.0f), At(4, 50.0f)}, 2) == 2);
    // Solo: our Link.
    CHECK(NextPick(boss, std::vector<Fit>{At(0, 5.0f)}, 0) == 0);
    CHECK(NextPick(boss, std::vector<Fit>{}, 0) == 0);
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
