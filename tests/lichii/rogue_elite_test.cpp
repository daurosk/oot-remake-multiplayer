// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2, elites and champion waves (lichii/hook/coop_rogue_elite.h; coord reports/design-rogue-hordes.md
// phase 2, appendix B): the elite roll by seed, its percents and experience, the champion wave's first entry and the
// wave clock's hold, the director's elite asks and bind lines.
#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_rogue_director.h"
#include "coop_rogue_elite.h"
#include "coop_rogue_waves.h"

namespace re = CoopRogueElite;
namespace rw = CoopRogueWaves;
namespace rd = CoopRogueDirector;

TEST_CASE("rogue elite: the chance grows from wave 6 to 25 percent") {
    CHECK(re::EliteChancePct(1) == 0);
    CHECK(re::EliteChancePct(5) == 0);
    CHECK(re::EliteChancePct(6) == 11);
    CHECK(re::EliteChancePct(20) == 25);
    CHECK(re::EliteChancePct(200) == 25);
}

TEST_CASE("rogue elite: the roll is the seed's, and an elite needs cost x 3 of the budget left") {
    for (std::uint32_t i = 0; i < 50; ++i) {
        CHECK(re::EliteRoll(7, 9, i) == re::EliteRoll(7, 9, i));
        CHECK(re::IsElite(7, 9, i, 3, 100) == re::IsElite(7, 9, i, 3, 100));
        CHECK_FALSE(re::IsElite(7, 9, i, 3, 8));   // 3 x 3 = 9 > 8
        CHECK_FALSE(re::IsElite(7, 5, i, 1, 100)); // before wave 6
    }
    CHECK(re::EliteRoll(7, 9, 0) != re::EliteRoll(8, 9, 0));
    CHECK(re::EliteRoll(7, 9, 0) != re::EliteRoll(7, 10, 0));
    CHECK(re::EliteRoll(7, 9, 0) != re::EliteRoll(7, 9, 1));
}

TEST_CASE("rogue elite: Plan makes elites from wave 6 at about the chance, never a champion elite") {
    unsigned entries = 0, elites = 0;
    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        for (unsigned w = 1; w <= 5; ++w) {
            for (const auto& m : rw::Plan(seed, w, 2)) {
                CHECK_FALSE(m.elite);
            }
        }
        for (const auto& m : rw::Plan(seed, 20, 4)) {
            if (m.kind >= rw::kKinds.size()) {
                continue;   // (a boss: Plan's default options have none)
            }
            const bool told = re::HasTell(rw::kKinds[m.kind].actor);
            entries += told ? 1 : 0;
            if (m.elite) {
                ++elites;
                CHECK(rw::kKinds[m.kind].tier != rw::Tier::champion);
                CHECK(told);   // N4: a kind with no tell is never an elite
            }
        }
    }
    // 25 % of the rolls of a kind with a tell whose budget fits; the last entries of a list rarely fit cost x 3.
    REQUIRE(entries > 0);
    CHECK(elites > entries * 8 / 100);
    CHECK(elites < entries * 30 / 100);
}

TEST_CASE("rogue elite: a champion wave opens with an unlocked champion, other waves have none") {
    CHECK_FALSE(re::ChampionWave(0));
    CHECK_FALSE(re::ChampionWave(4));
    CHECK(re::ChampionWave(5));
    CHECK_FALSE(re::ChampionWave(6));
    CHECK(re::ChampionWave(10));
    CHECK(re::ChampionWave(15));
    bool silver_at_10 = false, white_at_15 = false;
    for (std::uint64_t seed = 0; seed < 60; ++seed) {
        for (unsigned w = 5; w <= 15; w += 5) {
            const auto plan = rw::Plan(seed, w, 1);
            REQUIRE_FALSE(plan.empty());
            const auto& first = rw::kKinds[plan[0].kind];
            REQUIRE(first.tier == rw::Tier::champion);
            CHECK(first.first_wave <= w);
            if (w == 5) CHECK(first.actor == "Enemy_IronKnuckle_Black");
            if (w == 10 && first.actor == "Enemy_IronKnuckle_Silver") silver_at_10 = true;
            if (w == 15 && first.actor == "Enemy_IronKnuckle_White") white_at_15 = true;
            for (std::size_t i = 1; i < plan.size(); ++i) {
                CHECK(rw::kKinds[plan[i].kind].tier != rw::Tier::champion);
            }
        }
        for (const auto& m : rw::Plan(seed, 7, 3)) {
            CHECK(rw::kKinds[m.kind].tier != rw::Tier::champion);
        }
    }
    CHECK(silver_at_10);
    CHECK(white_at_15);
}

TEST_CASE("rogue elite: the six P2 kinds come into waves from their first wave") {
    bool redead = false, freezard = false, likelike = false;
    for (std::uint64_t seed = 0; seed < 100; ++seed) {
        for (const auto& m : rw::Plan(seed, 6, 1)) {
            CHECK(rw::kKinds[m.kind].actor != "Enemy_ReDead");   // (first wave 7)
        }
        for (const auto& m : rw::Plan(seed, 9, 2)) {
            const auto a = rw::kKinds[m.kind].actor;
            redead = redead || a == "Enemy_ReDead";
            freezard = freezard || a == "Enemy_Freezard";
            likelike = likelike || a == "Enemy_LikeLike";
        }
    }
    CHECK(redead);
    CHECK(freezard);
    CHECK(likelike);
}

TEST_CASE("rogue elite: percents x 3 life and x 1.5 damage, capped, and experience") {
    CHECK(re::PercentsOf(1, false) == re::Percents{100, 100});
    CHECK(re::PercentsOf(1, true) == re::Percents{300, 150});
    CHECK(re::PercentsOf(6, true) == re::Percents{450, 187});   // 150 x 3, 125 x 1.5 (whole percent, down)
    CHECK(re::PercentsOf(10, true).life == 500);                // 190 x 3 capped at kMaxHpPct
    CHECK(re::PercentsOf(61, true).damage == 400);              // capped at kMaxDamagePct
    CHECK(re::PercentsOf(12, false) == re::Percents{static_cast<std::uint16_t>(rw::LifePct(12)),
                                                    static_cast<std::uint16_t>(rw::DamagePct(12))});
    const auto* moblin = rw::FindKind("Moblin");
    const auto* knuckle = rw::FindKind("IronKnuckle_Silver");
    REQUIRE(moblin != nullptr);
    REQUIRE(knuckle != nullptr);
    CHECK(rw::XpOf(*moblin, true, 1) == 3 * rw::XpOf(*moblin, false, 1));
    CHECK(rw::XpOf(*knuckle, false, 1) == 60);
}

TEST_CASE("rogue elite: N4 tells are the scan's own keys, every other kind is never an elite") {
    CHECK(re::TellKey("Enemy_TorchSlug") == std::optional<std::string_view>("Eye_Red"));
    CHECK(re::TellKey("Enemy_Gibdo") == std::optional<std::string_view>("EyeLight_Omen"));
    CHECK(re::TellKey("Enemy_ReDead") == std::optional<std::string_view>("EyeLight_Omen"));
    unsigned told = 0;
    for (const auto& k : rw::kKinds) {
        told += re::HasTell(k.actor) ? 1 : 0;
        if (k.tier == rw::Tier::champion) {
            CHECK_FALSE(re::HasTell(k.actor));
        }
    }
    CHECK(told == 3);
    CHECK_FALSE(re::HasTell("Enemy_Moblin"));
    CHECK_FALSE(re::HasTell("Enemy_Freezard"));   // its cold air is every Freezard's look
    CHECK_FALSE(re::HasTell("TorchSlug"));        // (the actor's whole name only)
    // No elite of a kind without a tell in any wave, seed or party size.
    for (std::uint64_t seed = 0; seed < 60; ++seed) {
        for (unsigned w = 6; w <= 30; w += 3) {
            for (const auto& m : rw::Plan(seed, w, 1 + seed % 4)) {
                if (m.elite) {
                    CHECK(re::HasTell(rw::RowAt(m.kind)->actor));
                }
            }
        }
    }
}

TEST_CASE("rogue elite: the wave clock holds a champion wave until its champion is down, at most 90 s") {
    re::ChampionClock c;
    CHECK(c.Tick(0) == 1);
    CHECK(c.Tick(29'999) == 1);
    CHECK(c.Tick(30'000) == 2);
    CHECK(c.Tick(119'999) == 4);
    CHECK(c.Tick(120'000) == 5);   // the champion wave began at 120 s
    CHECK_FALSE(c.Holding(140'000));
    CHECK(c.Tick(150'000) == 5);   // held past its 30 s
    CHECK(c.Holding(150'000));
    c.ChampionDone(4, 155'000);    // (another wave's: nothing)
    CHECK(c.Tick(160'000) == 5);
    c.ChampionDone(5, 165'000);
    CHECK_FALSE(c.Holding(165'000));
    CHECK(c.Tick(165'000) == 6);   // the next wave begins at the champion's death
    CHECK(c.WaveStartMs() == 165'000);
    CHECK(c.Tick(194'999) == 6);
    CHECK(c.Tick(195'000) == 7);

    // Down early: the wave still lasts its 30 s.
    re::ChampionClock early;
    early.Resume(10, 0);
    early.ChampionDone(10, 5'000);
    CHECK(early.Tick(29'999) == 10);
    CHECK(early.Tick(30'000) == 11);

    // Never down (or given up): 90 s at most.
    re::ChampionClock never;
    never.Resume(15, 1'000);
    CHECK(never.Tick(90'999) == 15);
    CHECK(never.Tick(91'000) == 16);

    // A long jump of time passes several waves at once, holds included.
    re::ChampionClock jump;
    CHECK(jump.Tick(500'000) == 13);   // 1-4 to 120 s, 5 held to 210 s, 6-9 to 330 s, 10 held to 420 s, 11, 12, 13 at 480 s
}

TEST_CASE("rogue elite: the director asks elites and champions as planned and says them at bind") {
    rd::Director d;
    d.Start(1, 99, 1);
    const auto champion = d.Tick(0, 5, 1, rd::Counts{}, rd::CapsFor(false));
    REQUIRE_FALSE(champion.empty());
    CHECK(rw::kKinds[champion[0].kind].tier == rw::Tier::champion);
    d.Bound(champion[0].tag);
    bool said = false;
    for (const auto& line : d.TakeLines()) {
        said = said || line.rfind("rogue: champion IronKnuckle_Black of wave 5 up", 0) == 0;
    }
    CHECK(said);

    bool found = false;
    for (std::uint64_t seed = 1; seed < 200 && !found; ++seed) {
        const auto plan = rw::Plan(seed, 8, 1);
        std::size_t first_elite = plan.size();
        for (std::size_t i = 0; i < plan.size() && i < 4; ++i) {
            if (plan[i].elite) {
                first_elite = i;
                break;
            }
        }
        if (first_elite == plan.size()) {
            continue;
        }
        found = true;
        rd::Director e;
        e.Start(2, seed, 1);
        const auto asks = e.Tick(0, 8, 1, rd::Counts{}, rd::CapsFor(false));
        REQUIRE(asks.size() > first_elite);
        for (std::size_t i = 0; i < asks.size(); ++i) {
            CHECK(asks[i].elite == plan[i].elite);
            CHECK(e.EliteOf(asks[i].tag) == plan[i].elite);
        }
        e.Bound(asks[first_elite].tag);
        const auto lines = e.TakeLines();
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find("elite ") != std::string::npos);
        CHECK(lines[0].find("life 500% damage 202%") != std::string::npos);   // wave 8: 170 x 3 capped at 500, 135 x 1.5
        const auto tell = re::TellKey(rw::kKinds[asks[first_elite].kind].actor);
        REQUIRE(tell.has_value());
        CHECK(lines[0].find("tell " + std::string(*tell)) != std::string::npos);
        // Its kill gives x 3 its plain XP (build-trial-xp-strength-0152).
        const auto kill = e.Died(asks[first_elite].tag);
        REQUIRE(kill.has_value());
        CHECK(kill->elite);
        CHECK(kill->xp == rw::XpOf(rw::kKinds[asks[first_elite].kind], true, kill->wave));
        CHECK(kill->xp > rw::XpOf(rw::kKinds[asks[first_elite].kind], false, kill->wave));
    }
    CHECK(found);
    CHECK_FALSE(d.EliteOf(123456));
}

TEST_CASE("design-rogue-bosses B1: a boss wave holds up to 180 s, a pair until both fall") {
    re::ChampionClock c;
    c.SetBosses(true);
    c.Resume(10, 0);
    CHECK(c.HoldMostMs() == re::kBossHoldMostMs);
    CHECK(c.Tick(100'000) == 10);  // past the champion's 90 s: still held
    c.ChampionDone(10, 110'000, 2);
    CHECK(c.Tick(111'000) == 10);  // one of the pair
    c.ChampionDone(10, 120'000, 2);
    CHECK(c.Tick(120'000) == 11);
    // Not dead: the wave goes on at 180 s.
    c.Resume(20, 0);
    CHECK(c.Tick(179'999) == 20);
    CHECK(c.Tick(180'000) == 21);
    // Boss waves off: a 10th wave is a plain champion wave (90 s).
    re::ChampionClock off;
    off.Resume(10, 0);
    CHECK(off.HoldMostMs() == re::kChampionHoldMostMs);
    CHECK(off.Tick(90'000) == 11);
    // Wave 15 with bosses on: a champion wave as before.
    c.Resume(15, 0);
    CHECK(c.HoldMostMs() == re::kChampionHoldMostMs);
    c.Reset();
    CHECK(c.Wave() == 1);
    c.Resume(10, 0);
    CHECK(c.HoldMostMs() == re::kBossHoldMostMs);  // (Reset keeps the run's setting)
}

TEST_CASE("design-rogue-bosses B1: the director asks a boss wave's boss on the run owner only, and says its bind") {
    for (const bool owner : {true, false}) {
        rd::Director d;
        d.SetPlanOptions({true, 0}, owner);
        d.Start(1, 42, 2);
        std::uint64_t now = 0;
        std::vector<rd::Ask> all;
        for (int i = 0; i < 100; ++i) {
            const auto asks = d.Tick(now, 10, 2, rd::Counts{}, rd::CapsFor(false), CoopRogueArena::Share{static_cast<std::uint8_t>(owner ? 0 : 1), 2});
            all.insert(all.end(), asks.begin(), asks.end());
            now += rw::kWaveRules.pulse_ms;
            if (asks.empty() && d.Waiting() == 0) break;
        }
        std::size_t bosses = 0;
        for (const auto& a : all) {
            if (rw::IsBossIndex(a.kind)) {
                ++bosses;
                d.Bound(a.tag);
            }
        }
        CHECK(bosses == (owner ? 2u : 0u));  // (wave 10: the Lizalfos pair)
        bool said = false;
        for (const auto& l : d.TakeLines()) said = said || l.find("rogue: boss MiddleBoss_Lizalfos of wave 10 up") == 0;
        CHECK(said == owner);
    }
}
