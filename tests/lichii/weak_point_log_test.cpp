// SPDX-License-Identifier: GPL-3.0-or-later
// build-boss-weak-points-p0-0152: the weak-point log lines (coop_weak_point_log.h).
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_weak_point_log.h"

namespace wp = CoopWeakPointLog;

namespace {

constexpr std::uint64_t kStart = 100'000'000;

wp::Boss Dodongo(std::string animation, bool ours = true) {
    wp::Boss b;
    b.actor = 0x1000;
    b.name = "Enemy_DungeonBoss_Dodongo";
    b.animation = std::move(animation);
    b.owner = 1;
    b.ours = ours;
    b.guard.read = true;
    b.guard.bodies = 16;
    return b;
}

std::size_t With(const std::vector<std::string>& lines, std::string_view text) {
    std::size_t n = 0;
    for (const auto& l : lines) {
        n += l.find(text) != std::string::npos ? 1 : 0;
    }
    return n;
}

}  // namespace

TEST_CASE("weak point log: a guard and a flag are said when they change, not each walk") {
    wp::Log log;
    wp::Boss b = Dodongo("Walk", false);
    b.flags[4] = true;
    log.See(b, kStart);
    auto lines = log.Take(kStart);
    CHECK(With(lines, "guard of our copy of P1's Enemy_DungeonBoss_Dodongo: first read, takes hits") == 1);
    CHECK(With(lines, "DungeonBossDodongo_IsInvincible=1") == 1);
    log.See(b, kStart + 33'000);
    CHECK(log.Take(kStart + 33'000).empty());
    b.flags[4] = false;
    b.guard.takes_no_hit = true;
    log.See(b, kStart + 66'000);
    lines = log.Take(kStart + 66'000);
    CHECK(lines.size() == 2);
    CHECK(With(lines, "TAKES NO HIT") == 1);
    CHECK(With(lines, "DungeonBossDodongo_IsInvincible=0") == 1);
}

TEST_CASE("weak point log: a guard that flickers is capped per fight, and a new fight counts anew") {
    wp::Log log;
    wp::Boss b = Dodongo("Walk");
    std::uint64_t now = kStart;
    std::size_t said = 0;
    for (int i = 0; i < 500; ++i) {
        b.guard.names = i % 2;
        log.See(b, now += 33'000);
        said += log.Take(now).size();
    }
    CHECK(said == wp::kGuardLines);
    now += wp::kFightGapUs + 1;
    log.See(b, now);
    CHECK(log.Take(now).size() == 1);
}

TEST_CASE("weak point log: a shot's end near a boss tells whether a hit was taken") {
    wp::Log log;
    wp::Boss b = Dodongo("Walk");
    log.See(b, kStart);
    (void)log.Take(kStart);
    log.ShotEnd("Item_Seed", "hit", {1.0f, 0.0f, 0.0f}, kStart);
    log.ShotEnd("Item_Seed", "hit", {500.0f, 0.0f, 0.0f}, kStart);  // (nowhere near him)
    CHECK(log.Take(kStart + 100'000).empty());
    auto lines = log.Take(kStart + wp::kShotWaitUs);
    REQUIRE(lines.size() == 1);
    CHECK(With(lines, "NO hit taken by any boss") == 1);

    log.ShotEnd("Item_Seed", "hit", {1.0f, 0.0f, 0.0f}, kStart + 600'000);
    b.hit = true;
    log.See(b, kStart + 650'000);
    lines = log.Take(kStart + 600'000 + wp::kShotWaitUs);
    REQUIRE(lines.size() == 1);
    CHECK(With(lines, "hit taken by Enemy_DungeonBoss_Dodongo") == 1);
}

TEST_CASE("weak point log: a bomb near an inhaling King Dodongo is followed until it goes") {
    wp::Log log;
    log.See(Dodongo("Walk"), kStart);
    (void)log.Take(kStart);
    log.Bombs({{0x2000, "Item_Bomb", {8.0f, 0.0f, 0.0f}, true}}, kStart);
    CHECK(log.Take(kStart).empty());  // (he does not inhale)
    log.See(Dodongo("Inhale"), kStart + 100'000);
    log.Bombs({{0x2000, "Item_Bomb", {7.0f, 0.0f, 0.0f}, true}}, kStart + 100'000);
    auto lines = log.Take(kStart + 100'000);
    CHECK(With(lines, "bomb near: another player's Item_Bomb") == 1);
    CHECK(With(lines, "closing 10.0 m/s") == 1);
    log.Bombs({{0x2000, "Item_Bomb", {6.9f, 0.0f, 0.0f}, true}}, kStart + 133'000);
    CHECK(log.Take(kStart + 133'000).empty());  // (not each walk)
    log.Bombs({}, kStart + 166'000);
    lines = log.Take(kStart + 166'000);
    CHECK(With(lines, "bomb gone: another player's Item_Bomb") == 1);
    log.Bombs({}, kStart + 200'000);
    CHECK(log.Take(kStart + 200'000).empty());
}

TEST_CASE("weak point log: a hit record is said once per kind") {
    wp::Log log;
    std::array<std::uint32_t, 11> words{1, 2, 3};
    log.HitRecord("Enemy_DekuBaba", "Player_Child", true, 6, words, 0x03010103, 1);
    log.HitRecord("Enemy_DekuBaba", "Player_Child", true, 6, words, 0x03010103, 1);
    CHECK(With(log.Take(kStart), "hit record on Enemy_DekuBaba by 'Player_Child' (ours, our newest shot's cause 6)") == 1);
    for (std::uint32_t i = 0; i < 20; ++i) {
        words[0] = 100 + i;
        log.HitRecord("Enemy_DekuBaba", "Player_Child", true, 6, words, 0x03010103, 1);
    }
    CHECK(log.Take(kStart).size() == wp::kRecordsPerKind - 1);
}

TEST_CASE("weak point log: the boss flags are found by name in the blackboard") {
    std::map<std::uint64_t, std::uint8_t> bytes;
    const auto put = [&bytes](std::uint64_t at, const void* from, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            bytes[at + i] = static_cast<const std::uint8_t*>(from)[i];
        }
    };
    const auto put64 = [&put](std::uint64_t at, std::uint64_t v) { put(at, &v, sizeof v); };
    const auto put32 = [&put](std::uint64_t at, std::int32_t v) { put(at, &v, sizeof v); };
    const auto read = [&bytes](std::uint64_t at, void* out, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(at + i);
            static_cast<std::uint8_t*>(out)[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    };
    put64(0x1000 + 0x270, 0x2000);
    put64(0x2000, 0x3000);
    put64(0x3000 + 0x10, 0x4000);
    put32(0x4000 + 0x188, 3);
    put64(0x4000 + 0x190, 0x5000);
    put32(0x4000 + 0x198, 3);
    put64(0x4000 + 0x1a0, 0x6000);
    const std::array<std::string, 3> names{"DungeonBossGohma_IsEnabledGuardLonger", "DungeonBossGohma_IsEnabledGuard",
                                           "DungeonBossCommon_IsChanceTime"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        put64(0x5000 + 8 * i, 0x7000 + 0x100 * i);
        put(0x7000 + 0x100 * i, names[i].c_str(), names[i].size() + 1);
    }
    const std::uint8_t on = 1;
    put(0x6000 + 1, &on, 1);
    wp::FlagReader reader;
    const wp::Flags f = reader.Get(0x1000, "Enemy_DungeonBoss_Gohma", kStart, read);
    CHECK(f[6] == std::optional<bool>(true));
    CHECK(f[8] == std::optional<bool>(false));
    CHECK_FALSE(f[0].has_value());  // (King Dodongo's)
    CHECK_FALSE(f[7].has_value());  // (not in this blackboard)
}
