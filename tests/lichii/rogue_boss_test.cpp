// SPDX-License-Identifier: GPL-3.0-or-later
// design-rogue-bosses B0: coop_rogue_boss.h (the wrap's list of the run's mini-bosses, the owner's death rule).
#include <doctest/doctest.h>

#include <array>
#include <set>
#include <string>
#include <vector>

#include "coop_rogue_boss.h"
#include "coop_rogue_waves.h"
#include "coop/protocol/spawn_guard.hpp"

namespace rb = CoopRogueBoss;

TEST_CASE("rogue bosses: the boss table is the guard's list") {
    const auto guard = coop::protocol::spawn_guard::TrialBosses();
    CHECK(guard.size() == CoopRogueWaves::kBossKinds.size());
    for (const auto& b : CoopRogueWaves::kBossKinds) {
        INFO(std::string(b.kind.actor));
        CHECK(rb::IsTrialBoss(b.kind.actor));
        CHECK(b.kind.tier == CoopRogueWaves::Tier::boss);
        CHECK(coop::protocol::spawn_guard::KindOf(b.kind.actor, false) == coop::protocol::spawn_guard::Kind::trial_boss);
        CHECK(CoopRogueWaves::FindKind(b.kind.actor) == nullptr);  // never a wave's plain kind
    }
    CHECK(CoopRogueWaves::FindBoss("FlareDancer") == &CoopRogueWaves::kBossKinds[1]);
    CHECK(CoopRogueWaves::FindBoss("middleboss_poe_meg") == &CoopRogueWaves::kBossKinds[2]);
    CHECK(CoopRogueWaves::FindBoss("Enemy_MiddleBoss_Lizalfos") == &CoopRogueWaves::kBossKinds[0]);
    CHECK(CoopRogueWaves::FindBoss("Lizalfos") == &CoopRogueWaves::kBossKinds[0]);
    CHECK(CoopRogueWaves::FindBoss("Moblin") == nullptr);
    CHECK_FALSE(rb::IsTrialBoss("Enemy_MiddleBoss_DarkLink"));
}

TEST_CASE("rogue bosses: a request a rogue boss starts is refused, nothing without one") {
    rb::Registry reg;
    const std::array<rb::Starter, 1> starter{{{0x1000, 7}}};
    CHECK_FALSE(reg.Any());
    CHECK_FALSE(reg.Refuses(starter, "Anything"));
    rb::Live l;
    l.address = 0x5000;
    l.actor = "Enemy_MiddleBoss_FlareDancer";
    l.unit = 0x1000;
    l.id = 7;
    reg.Publish({l});
    CHECK(reg.Any());
    CHECK(reg.Refuses(starter, "FireTemple_MiddleBossAppear") == std::optional<std::string>("Enemy_MiddleBoss_FlareDancer"));
    const std::array<rb::Starter, 1> other{{{0x1000, 8}}};
    CHECK_FALSE(reg.Refuses(other, "Shop_Talk"));       // another actor's request: the game decides
    const std::array<rb::Starter, 1> empty{{{0x1000, 0xffffffffu}}};
    l.id = 0xffffffffu;
    reg.Publish({l});
    CHECK_FALSE(reg.Refuses(empty, "Shop_Talk"));       // an empty link is no one's
    const auto lines = reg.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("refused (its own ask, 1x)") != std::string::npos);
    reg.Publish({});
    CHECK_FALSE(reg.Any());
}

TEST_CASE("rogue bosses: the owner's death rule (self, deleted 10 s after life 0, alive line)") {
    rb::Watch w;
    std::set<std::uint64_t> walk{0x10, 0x20};
    std::vector<rb::Watch::Seen> ours{{0x10, "Enemy_MiddleBoss_Lizalfos", false},
                                      {0x20, "Enemy_MiddleBoss_FlareDancer", false}};
    auto out = w.Step(ours, walk, 1000);
    CHECK(out.lines.size() == 2);  // risen
    CHECK(w.Tracks(0x10));
    out = w.Step(ours, walk, 61'000);
    CHECK(out.lines.size() == 2);  // alive after 60 s
    // Lizalfos dies and goes by itself; Flare Dancer dies and stays (its death waits for its refused scene).
    ours[0].dead = true;
    ours[1].dead = true;
    w.Step(ours, walk, 62'000);
    ours.clear();  // (off the made list once dead: the Watch still follows them)
    walk.erase(0x10);
    out = w.Step(ours, walk, 63'000);
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "rogue: boss Enemy_MiddleBoss_Lizalfos died (self, 1000 ms after life 0)");
    CHECK(out.remove.empty());
    out = w.Step(ours, walk, 71'999);
    CHECK(out.remove.empty());
    out = w.Step(ours, walk, 72'000);
    REQUIRE(out.remove.size() == 1);
    CHECK(out.remove[0] == 0x20);
    out = w.Step(ours, walk, 73'000);
    CHECK(out.remove.empty());  // asked once
    walk.erase(0x20);
    out = w.Step(ours, walk, 74'000);
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "rogue: boss Enemy_MiddleBoss_FlareDancer died (deleted)");
    CHECK(w.Count() == 0);
}

TEST_CASE("rogue bosses: a boss handed to another owner alive is no longer followed here") {
    rb::Watch w;
    const std::set<std::uint64_t> walk{0x10};
    w.Step({{0x10, "Enemy_MiddleBoss_Poe_Meg", false}}, walk, 0);
    CHECK(w.Tracks(0x10));
    const auto out = w.Step({}, walk, 100);
    CHECK(out.lines.empty());
    CHECK_FALSE(w.Tracks(0x10));
}
