// Trial of Courage, the wave rules (lichii/hook/coop_rogue_waves.h; coord reports/design-rogue-hordes.md appendix A,
// B, P0 step 6): Budget's curve points, Plan the same for the same seed and another for another, never over budget,
// never a kind before its first wave, champions only as a champion wave's first (P2); the percents and experience.
#include <doctest/doctest.h>

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "coop_rogue_waves.h"

namespace rw = CoopRogueWaves;

TEST_CASE("rogue waves: Budget hits appendix B's points") {
    // build-trial-horde-5x-0144: appendix B's points x 5 (the owner's "about 5x the enemies", rc-0144-3).
    CHECK(rw::kWaveRules.horde_times == 5);
    CHECK(rw::Budget(1, 1) == 8 * 5);
    CHECK(rw::Budget(5, 1) == 16 * 5);
    CHECK(rw::Budget(10, 1) == 26 * 5);
    CHECK(rw::Budget(1, 2) == 12 * 5);
    CHECK(rw::Budget(5, 4) == 40 * 5);
    CHECK(rw::Budget(10, 4) == 65 * 5);
    CHECK(rw::Budget(0, 0) == rw::Budget(1, 1));  // below 1 counts as 1
}

TEST_CASE("rogue waves: Plan is the same for the same seed, another for another") {
    for (unsigned w = 1; w <= 12; ++w) {
        const auto a = rw::Plan(42, w, 2);
        const auto b = rw::Plan(42, w, 2);
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(a[i].kind == b[i].kind);
            CHECK(a[i].elite == b[i].elite);
        }
    }
    std::set<std::string> lists;   // (a std::string per plan: g++ 13 -O2 read set<vector<uint8_t>>'s memcmp as stringop-overread)
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
        std::string kinds;
        for (const auto& m : rw::Plan(seed, 10, 2)) {
            kinds.push_back(static_cast<char>(m.kind));
        }
        lists.insert(kinds);
    }
    CHECK(lists.size() > 1);
}

TEST_CASE("rogue waves: Plan spends the budget exactly, kinds only from their first wave, champions first only") {
    for (std::uint64_t seed = 0; seed < 40; ++seed) {
        for (unsigned w = 1; w <= 20; ++w) {
            for (unsigned p = 1; p <= 4; ++p) {
                unsigned spent = 0;
                const auto plan = rw::Plan(seed, w, p);
                for (std::size_t i = 0; i < plan.size(); ++i) {
                    const auto& m = plan[i];
                    REQUIRE(m.kind < rw::kKinds.size());
                    const auto& k = rw::kKinds[m.kind];
                    CHECK(k.first_wave <= w);
                    CHECK(rw::InPlan(k));
                    const bool champion = k.tier == rw::Tier::champion;
                    CHECK(champion == (i == 0 && w % 5 == 0));   // (wave 5's budget 16 always fits a 10)
                    if (w < 6 || champion) {
                        CHECK_FALSE(m.elite);
                    }
                    spent += m.elite ? k.cost * 3 : k.cost;
                }
                // Never over; and nothing left over (Stalchild costs 1 from wave 1: it always fits the rest).
                CHECK(spent == rw::Budget(w, p));
            }
        }
    }
}

TEST_CASE("rogue waves: life and damage percents, capped") {
    CHECK(rw::LifePct(1) == 100);
    CHECK(rw::LifePct(2) == 110);
    CHECK(rw::LifePct(41) == 500);
    CHECK(rw::LifePct(100) == 500);
    CHECK(rw::DamagePct(1) == 100);
    CHECK(rw::DamagePct(3) == 110);
    CHECK(rw::DamagePct(61) == 400);
    CHECK(rw::DamagePct(200) == 400);
}

TEST_CASE("rogue waves: fix-trial-guards-idle-0144: the rail guard Moblin is never in a wave") {
    const auto* moblin = rw::FindKind("Moblin");
    REQUIRE(moblin != nullptr);
    CHECK_FALSE(rw::InPlan(*moblin));
    const auto index = rw::IndexOf("Enemy_Moblin");
    REQUIRE(index.has_value());
    for (std::uint64_t seed = 0; seed < 40; ++seed) {
        for (unsigned w = 1; w <= 30; ++w) {
            for (unsigned p = 1; p <= 4; ++p) {
                for (const auto& m : rw::Plan(seed, w, p)) {
                    CHECK(m.kind != *index);
                }
            }
        }
    }
}

TEST_CASE("rogue waves: experience and kind names") {
    const auto* moblin = rw::FindKind("Moblin");
    REQUIRE(moblin != nullptr);
    CHECK(moblin->actor == "Enemy_Moblin");
    CHECK(rw::FindKind("enemy_moblin") == moblin);
    CHECK(rw::FindKind("Moblin_Club") == nullptr);  // not in v1 (appendix A)
    CHECK(rw::FindKind("") == nullptr);
    CHECK(rw::XpOf(*moblin, false, 1) == 6);    // cost 3 x medium 2 x 100 %
    CHECK(rw::XpOf(*moblin, true, 1) == 18);    // an elite: x 3
    const auto* knuckle = rw::FindKind("IronKnuckle_Black");
    REQUIRE(knuckle != nullptr);
    CHECK(rw::XpOf(*knuckle, false, 1) == 60);  // cost 10 x champion 6
}

TEST_CASE("build-trial-xp-strength-0152: a kill's XP follows the enemy's strength (tier, wave, elite)") {
    const auto xp = [](std::string_view kind, unsigned wave, bool elite = false) {
        const auto* row = rw::FindKind(kind);
        REQUIRE(row != nullptr);
        return rw::XpOf(*row, elite, wave);
    };
    // The owner's log kinds (12-20: BabyDodongo 1, Tektite_Red 1, Tektite_Blue 2, TorchSlug 2, Wolfos 3 at every wave).
    CHECK(xp("BabyDodongo", 1) == 1);
    CHECK(xp("BabyDodongo", 20) == 3);     // 1 x 290 %
    CHECK(xp("Tektite_Blue", 1) == 2);
    CHECK(xp("TorchSlug", 1) == 4);        // 2 x medium 2
    CHECK(xp("Wolfos", 1) == 6);
    CHECK(xp("Wolfos", 10) == 11);         // 6 x 190 % = 11.4
    CHECK(xp("Stalfos", 1) == 20);         // 5 x heavy 4: twenty Baby Dodongos
    CHECK(xp("Stalfos", 20) == 58);
    CHECK(xp("Dinolfos", 10) == 38);
    CHECK(xp("Stalfos", 99) == 100);       // LifePct stops at 500 %
    // Each tier above the one below at the same wave (the cheapest heavy over the dearest medium, ...).
    for (unsigned w : {1u, 5u, 10u, 20u, 30u}) {
        std::array<unsigned, 4> lo{~0u, ~0u, ~0u, ~0u}, hi{};
        for (const auto& k : rw::kKinds) {
            if (!rw::InPlan(k)) continue;
            const auto t = static_cast<std::size_t>(k.tier);
            REQUIRE(t < 4);
            lo[t] = std::min(lo[t], rw::XpOf(k, false, w));
            hi[t] = std::max(hi[t], rw::XpOf(k, false, w));
        }
        for (std::size_t t = 1; t < 4; ++t) CHECK(lo[t] > hi[t - 1]);
    }
    // A later wave never gives less, wave 20 more than wave 1; an elite more than a plain one; never 0.
    for (const auto& k : rw::kKinds) {
        CHECK(rw::XpOf(k, false, 20) > rw::XpOf(k, false, 1));
        for (unsigned w = 1; w <= 60; ++w) {
            CHECK(rw::XpOf(k, false, w) >= 1);
            CHECK(rw::XpOf(k, true, w) > rw::XpOf(k, false, w));
            if (w > 1) CHECK(rw::XpOf(k, false, w) >= rw::XpOf(k, false, w - 1));
        }
    }
    for (const auto& b : rw::kBossKinds) {
        CHECK(rw::XpOf(b.kind, false, 20) > rw::XpOf(b.kind, false, 10));
    }
}

TEST_CASE("design-rogue-bosses B1: a boss opens every 10th wave with bosses on, none off, never before its first wave") {
    const rw::PlanOptions on{true, 0};  // BarinadeStage
    for (std::uint64_t seed = 1; seed < 40; ++seed) {
        for (unsigned w = 1; w <= 40; ++w) {
            const auto plan = rw::Plan(seed, w, 1, on);
            const std::size_t n = rw::BossEntries(plan);
            CHECK(n == (rw::BossWave(w) ? (plan[0].kind == rw::kBossIndex0 ? 2u : 1u) : 0u));
            for (std::size_t i = 0; i < plan.size(); ++i) {
                const rw::KindRow* row = rw::RowAt(plan[i].kind);
                REQUIRE(row != nullptr);
                CHECK(row->first_wave <= w);
                CHECK((row->tier == rw::Tier::boss) == (i < n));
                if (n != 0) CHECK(row->tier != rw::Tier::champion);  // (the boss in place of the champion)
            }
            const auto off = rw::Plan(seed, w, 1);
            CHECK(rw::BossEntries(off) == 0);
        }
    }
    // Wave 10: only Lizalfos (first wave 10): the pair; wave 20 adds Flare Dancer; Big Octo rises in no arena.
    const auto w10 = rw::Plan(7, 10, 1, on);
    REQUIRE(rw::BossEntries(w10) == 2);
    CHECK(rw::RowAt(w10[0].kind)->actor == "Enemy_MiddleBoss_Lizalfos");
    std::set<std::string> seen;
    for (std::uint64_t seed = 1; seed < 200; ++seed) {
        const auto p = rw::Plan(seed, 30, 2, on);
        seen.insert(std::string(rw::RowAt(p[0].kind)->actor));
    }
    CHECK(seen == std::set<std::string>{"Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_FlareDancer",
                                        "Enemy_MiddleBoss_Poe_Meg"});
    // The same plan in every game (the same options).
    CHECK(rw::Plan(99, 20, 3, on).size() == rw::Plan(99, 20, 3, on).size());
}

TEST_CASE("design-rogue-bosses B1: never over budget, a pair is one cost, a boss kill is cost x 10 x its wave's life") {
    const rw::PlanOptions on{true, 3};
    for (std::uint64_t seed = 1; seed < 40; ++seed) {
        for (unsigned w : {10u, 20u, 30u, 40u}) {
            const auto plan = rw::Plan(seed, w, 1, on);
            unsigned spent = 0;
            const std::size_t n = rw::BossEntries(plan);
            if (n != 0) spent += rw::RowAt(plan[0].kind)->cost;
            for (std::size_t i = n; i < plan.size(); ++i) {
                spent += rw::RowAt(plan[i].kind)->cost * (plan[i].elite ? 3u : 1u);
            }
            CHECK(spent <= rw::Budget(w, 1));
        }
    }
    CHECK(rw::XpOf(rw::kBossKinds[1].kind, false, 20) == 348);   // 12 x boss 10 x 290 % (build-trial-xp-strength-0152)
    CHECK(rw::IndexOf("Enemy_MiddleBoss_FlareDancer") == std::optional<std::uint8_t>(rw::kBossIndex0 + 1));
    CHECK(rw::IndexOf("Enemy_Moblin") == std::optional<std::uint8_t>(5));
    CHECK_FALSE(rw::IndexOf("Enemy_MiddleBoss_DarkLink"));
    CHECK(rw::RowAt(static_cast<std::uint8_t>(rw::kAllKinds)) == nullptr);
}

TEST_CASE("design-rogue-bosses B2: two bosses at 3-4 players from wave 20, never over two, one before") {
    const rw::PlanOptions on{true, 0};
    for (std::uint64_t seed = 1; seed < 60; ++seed) {
        for (unsigned players = 1; players <= 4; ++players) {
            for (unsigned w : {10u, 20u, 30u, 40u}) {
                const auto plan = rw::Plan(seed, w, players, on);
                const std::size_t n = rw::BossEntries(plan);
                CHECK(n <= rw::kBossRules.most);
                const bool pair = rw::BossAt(plan[0].kind)->pair;
                if (pair) {
                    CHECK(n == 2);
                } else if (w >= 20 && players >= 3) {
                    CHECK(n == 2);
                } else {
                    CHECK(n == 1);
                }
            }
        }
    }
    // Another kind when one fits (wave 30: three kinds in BarinadeStage).
    bool two_kinds = false;
    for (std::uint64_t seed = 1; seed < 60; ++seed) {
        const auto plan = rw::Plan(seed, 30, 4, on);
        if (!rw::BossAt(plan[0].kind)->pair) two_kinds = two_kinds || plan[0].kind != plan[1].kind;
    }
    CHECK(two_kinds);
}

TEST_CASE("design-rogue-bosses B3: the arena's own dungeon boss alone, from wave 30, its arena only, key off: never") {
    for (std::uint64_t seed = 1; seed < 40; ++seed) {
        const auto barinade = rw::Plan(seed, 30, 4, {true, 0, true});
        REQUIRE(rw::BossEntries(barinade) == 1);
        CHECK(rw::RowAt(barinade[0].kind)->actor == "Enemy_DungeonBoss_Barinade");
        const auto ganondorf = rw::Plan(seed, 40, 1, {true, 1, true});
        REQUIRE(rw::BossEntries(ganondorf) == 1);
        CHECK(rw::RowAt(ganondorf[0].kind)->actor == "Enemy_DungeonBoss_Ganondorf");
        // Wave 20: before its first wave: a mini-boss; the field: none of its own; key off: never.
        CHECK_FALSE(rw::BossAt(rw::Plan(seed, 20, 1, {true, 0, true})[0].kind)->arena_boss);
        CHECK_FALSE(rw::BossAt(rw::Plan(seed, 30, 1, {true, 3, true})[0].kind)->arena_boss);
        CHECK_FALSE(rw::BossAt(rw::Plan(seed, 30, 1, {true, 0, false})[0].kind)->arena_boss);
    }
    CHECK(rw::FindBoss("Barinade") == &rw::kBossKinds[4]);
}

TEST_CASE("build-trial-horde-5x-0144: a wave plans 5x the enemies, asked a few a pulse over the wave") {
    // Wave 1 has only cost-1 kinds: its plan is its budget, 8 solo before, 40 now; 2 players 12 -> 60.
    CHECK(rw::Plan(42, 1, 1).size() == 40);
    CHECK(rw::Plan(42, 1, 2).size() == 60);
    for (unsigned w = 1; w <= 12; ++w) {
        for (unsigned p = 1; p <= 4; ++p) {
            unsigned spent = 0;
            for (const auto& m : rw::Plan(7, w, p)) {
                spent += rw::RowAt(m.kind)->cost * (m.elite ? 3u : 1u);
            }
            CHECK(spent <= rw::Budget(w, p));
        }
    }
    // Spread over time: at most per_pulse asks a pulse (the frame's create calls), a pulse every 1.5 s: up to 80 asks
    // in a 30 s wave a game, past the awake caps (32 / 48) so the caps, not the pulse, set how many stand at once.
    CHECK(rw::kWaveRules.per_pulse == 4);
    CHECK(rw::kWaveRules.pulse_ms == 1'500);
    CHECK(rw::kWaveRules.wave_ms / rw::kWaveRules.pulse_ms * rw::kWaveRules.per_pulse == 80);
    CHECK(rw::kWaveRules.live_cap == 32);
    CHECK(rw::kWaveRules.live_cap_field == 48);
}
