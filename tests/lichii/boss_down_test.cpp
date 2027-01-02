// SPDX-License-Identifier: GPL-3.0-or-later
// boss-down-limit: one down of a rally boss takes at most its share of his life (coop_boss_down.h).
#include "../../lichii/hook/coop_boss_down.h"
#include "../../lichii/hook/coop_enhance.h"

#include <doctest/doctest.h>

#include "../../lichii/hook/coop_boss_fights.h"

#include <map>
#include <string>
#include <utility>

using CoopBossDown::Budget;

namespace {
constexpr const char* kGanon = "Enemy_DungeonBoss_PhantomGanon";
constexpr std::uint64_t kActor = 0x1000;

struct Fight {
    Budget budget;
    Budget::Look look{kActor, 42, 42, false, true, true, false, false};
    std::uint64_t now = 10'000;

    void See() { budget.See(kGanon, look, now += 100); }
    void Down() {
        look.down = true;
        See();
    }
    void Up() {
        look.down = false;
        See();
        now += CoopBossDown::kDownGapMs;
        See();
    }
    void Hit(std::int32_t hurt) {
        look.life -= budget.Step(kActor, look.life, hurt);
        See();
    }
};
}  // namespace

TEST_CASE("boss down: a new owner in the middle of a down goes on with its share, who joined in it too") {
    Fight copy;
    copy.look.ours = false;
    copy.See();
    copy.Down();
    copy.look.life = 33;  // the old owner's hits
    copy.See();
    CHECK(copy.budget.Guarded() == 0);
    copy.look.ours = true;
    copy.See();
    CHECK(copy.budget.Guarded() == kActor);
    copy.Hit(30);
    CHECK(copy.look.life == 28);

    Fight joined;
    joined.look.ours = false;
    joined.look.life = 33;
    joined.Down();
    joined.look.ours = true;
    joined.See();
    joined.Hit(30);
    CHECK(joined.look.life == 28);
}

TEST_CASE("boss down: alone he is the game's own, the other player down in a down does not lift the limit") {
    Fight f;
    f.look.others = false;
    f.See();
    f.Down();
    CHECK(f.budget.Guarded() == 0);
    f.Hit(30);
    CHECK(f.look.life == 12);

    Fight two;
    two.Down();
    two.look.others = false;  // the other one goes down
    two.See();
    two.Hit(30);
    CHECK(two.look.life == 28);
}

// boss-down-limit-rest: the other main bosses. No rally: outside his downs a fight is the game's own.
namespace {
struct Main {
    std::string boss;
    Budget budget;
    Budget::Look look;
    std::uint64_t now = 10'000;

    Main(std::string name, std::int32_t max) : boss(std::move(name)) {
        look.actor = kActor;
        look.life = look.max = max;
        look.ours = look.others = true;
    }
    void See(std::uint64_t ms = 100) { budget.See(boss, look, now += ms); }
    void Down() {
        look.down = true;
        See();
    }
    void Up() {
        look.down = look.reaction = false;
        See();
        See(CoopBossDown::kDownGapMs + 1);
    }
    void Hit(std::int32_t hurt) {
        look.life -= budget.Step(kActor, look.life, hurt);
        See();
    }
};
}  // namespace

TEST_CASE("boss down: every main boss dies after its solo count of downs, however many hit") {
    const struct {
        const char* boss;
        std::int32_t life;
        int downs;
    } rows[] = {{"Enemy_DungeonBoss_PhantomGanon", 42, 3}, {"Enemy_DungeonBoss_Ganondorf", 70, 5},
                {"Enemy_DungeonBoss_Gohma", 21, 3},      {"Enemy_DungeonBoss_Dodongo", 24, 3},
                {"Enemy_DungeonBoss_Barinade", 15, 4},   {"Enemy_DungeonBoss_Volvagia", 60, 5},
                {"Enemy_DungeonBoss_Morpha", 48, 5},     {"Enemy_DungeonBoss_BongoBongo", 56, 4},
                {"Enemy_DungeonBoss_Twinrova", 48, 4},   {"Enemy_DungeonBoss_Ganon", 36, 3},
                {"Enemy_DungeonBoss_Ganon_SecondHalfBattle", 18, 3}};
    for (const auto& row : rows) {
        CAPTURE(row.boss);
        const CoopBossDown::Limit* limit = CoopBossDown::LimitOf(row.boss);
        REQUIRE(limit != nullptr);
        CHECK(limit->downs == row.downs);
        Main f(row.boss, row.life);
        f.See();
        int downs = 0;
        while (f.look.life > 0 && downs < 20) {
            f.Down();
            ++downs;
            for (int hit = 0; hit < 40 && f.look.life > 0; ++hit) {
                f.Hit(4);
            }
            f.Up();
        }
        CHECK(downs == row.downs);
    }
    CHECK(CoopBossDown::LimitOf("Enemy_DungeonBoss_Koume") == nullptr);  // the sisters: the game's own
}

TEST_CASE("boss down: every main boss is asked for at the fight's start, so a late second player counts") {
    using coop::protocol::EnhanceState;
    for (const CoopBossDown::Limit& limit : CoopBossDown::kRest) {
        CAPTURE(limit.boss);
        CoopBossFights::Fights fights;
        CoopEnhance::Fights option;
        const CoopEnhance::Key key{CoopEnhance::Kind::enemy, 7};
        Main f(std::string(limit.boss), 60);
        // One walk, in WalkFights' order: the fights, the option of a begun one, then his lost life.
        const auto walk = [&](bool begun) {
            const CoopBossFights::Fights::Body here[] = {{limit.boss, kActor, begun}};
            fights.Walk(here);
            if (fights.Begun(limit.boss)) {
                fights.Told(limit.boss, option.Ask(key, 16, true).on);
            }
            if (f.look.life < f.look.max) {
                option.Hurt(key);
            }
            f.look.others = fights.On(limit.boss);
            f.See();
        };
        walk(false);
        CHECK(option.TakeOut().empty());  // he only stands there
        walk(true);
        const auto asked = option.TakeOut();  // no down and no damage yet
        REQUIRE(asked.size() == 1);
        CHECK(asked[0].state == EnhanceState::start);
        option.Answer({key.kind, key.id, EnhanceState::start, false, 1});  // one player is in
        walk(true);
        CHECK_FALSE(fights.On(limit.boss));
        option.Answer({key.kind, key.id, EnhanceState::start, true, 2});  // the second one comes
        walk(true);
        CHECK(fights.On(limit.boss));
        f.look.down = true;
        walk(true);
        f.look.life -= f.budget.Step(kActor, f.look.life, 1000);  // the first damage of the fight, everyone's at once
        CHECK(f.look.life == 60 - limit.down_life);
        walk(true);
        const auto hurt = option.TakeOut();
        REQUIRE(hurt.size() == 1);
        CHECK(hurt[0].state == EnhanceState::hurt);  // fixed only now
        CHECK(fights.On(limit.boss));
    }
}

TEST_CASE("boss down: the fight with Koume and Kotake goes on with Twinrova and is over with the last of them") {
    using CoopBossFights::Fights;
    constexpr std::string_view kKoume = "Enemy_DungeonBoss_Koume";
    constexpr std::string_view kKotake = "Enemy_DungeonBoss_Kotake";
    constexpr std::string_view kTwinrova = "Enemy_DungeonBoss_Twinrova";
    Fights fights;
    const Fights::Body sisters[] = {{kKoume, 0x1000, true, 7}, {kKotake, 0x2000, true, 7}};
    CHECK(fights.Walk(sisters).empty());
    CHECK(fights.Begun(kKoume));  // the option is asked with them, not at the fused one's first down
    const Fights::Body one[] = {{kKotake, 0x2000, true, 7}};
    CHECK(fights.Walk(one).empty());
    const Fights::Body fused[] = {{kTwinrova, 0x3000, true, 7}};
    CHECK(fights.Walk(fused).empty());
    CHECK(fights.Walk({}) == std::vector<std::string>{std::string(kTwinrova)});
}

TEST_CASE("boss down: a main boss takes the game's own damage before, between and without downs") {
    Main f("Enemy_DungeonBoss_Gohma", 21);
    f.See();
    CHECK(f.budget.Guarded() == 0);
    f.Hit(2);  // the shot that brings her down
    CHECK(f.look.life == 19);
    f.Down();
    f.Hit(30);
    CHECK(f.look.life == 12);
    f.look.down = false;
    f.Hit(30);  // a late hit just after
    CHECK(f.look.life == 12);
    f.Up();
    CHECK(f.budget.Guarded() == 0);
    f.Hit(3);
    CHECK(f.look.life == 9);
    f.Hit(30);  // no down read at all: never unkillable
    CHECK(f.look.life < 1);
}

TEST_CASE("boss down: a chain of hit reactions stays one down, and starts none") {
    Main f("Enemy_DungeonBoss_BongoBongo", 56);
    f.look.reaction = true;
    f.See();
    CHECK(f.budget.Guarded() == 0);
    f.look.reaction = false;
    f.Down();
    f.look.down = false;
    f.look.reaction = true;
    for (int i = 0; i < 60; ++i) {  // 6 s of hits, one after the other
        f.Hit(4);
    }
    f.Down();
    f.Hit(4);
    CHECK(f.look.life == 42);
}

TEST_CASE("boss down: the option's answer in the middle of a down, and a new owner who joined in it") {
    Main f("Enemy_DungeonBoss_Volvagia", 60);
    f.look.others = false;  // not answered yet
    f.Down();
    f.Hit(4);
    CHECK(f.look.life == 56);
    f.look.others = true;
    f.See();
    f.Hit(30);
    CHECK(f.look.life == 48);

    Main joined("Enemy_DungeonBoss_Barinade", 15);  // his downs begin at 15, 11, 7 and 3
    joined.look.life = 10;
    joined.look.ours = false;
    joined.Down();
    joined.look.ours = true;
    joined.See();
    joined.Hit(30);
    CHECK(joined.look.life == 7);
}

TEST_CASE("boss down: solo or the option off, a main boss is the game's own") {
    Main f("Enemy_DungeonBoss_Dodongo", 24);
    f.look.others = false;
    f.Down();
    CHECK(f.budget.Guarded() == 0);
    f.Hit(30);
    CHECK(f.look.life < 1);
}

TEST_CASE("boss down: who is in the fight goes by place alone") {
    using coop::protocol::Vec3;
    const Vec3 boss{0.0f, 100.0f, 0.0f};
    // Two players on one spot (both Links stand there after Try Again) are two.
    CHECK(CoopBossDown::UpNear(boss, {{1, {28.2f, 100.0f, -0.8f}}, {2, {28.2f, 100.0f, -0.9f}}}, 0) == 0b11);
    // Down, away or a Villain: not counted, beside us or not.
    CHECK(CoopBossDown::UpNear(boss, {{1, {5.0f, 100.0f, 0.0f}}, {2, {5.0f, 100.0f, 0.0f}}}, 1u << 2) == 0b01);
    // Past his area: not here.
    CHECK(CoopBossDown::UpNear(boss, {{1, {5.0f, 100.0f, 0.0f}}, {3, {41.0f, 100.0f, 0.0f}}}, 0) == 0b001);
    CHECK(CoopBossDown::UpNear(boss, {}, 0) == 0);
    std::map<std::uint8_t, Vec3> all;
    for (std::uint8_t p = 0; p <= coop::protocol::kMaxPlayers; ++p) all[p] = {1.0f, 100.0f, 1.0f};
    CHECK(CoopBossDown::UpNear(boss, all, 0) == 0xFFFF);  // (0 is no player)
}

TEST_CASE("boss down: a player with no body to aim at is in the fight by the place they send") {
    using coop::protocol::Vec3;
    const Vec3 boss{0.0f, 100.0f, 0.0f};
    const Vec3 spot{28.2f, 100.0f, -0.9f};
    const auto up = [&](std::map<std::uint8_t, Vec3> sent, const std::map<std::uint8_t, Vec3>& bodies) {
        return CoopBossDown::UpNear(boss, CoopBossDown::OtherPlaces(std::move(sent), bodies, 1), 0);
    };
    CHECK(up({{2, spot}}, {}) == 0b10);             // parked beside our own Link
    CHECK(up({}, {{2, spot}}) == 0b10);             // no place came yet: their body here
    CHECK(up({{2, {90.0f, 100.0f, 0.0f}}}, {{2, spot}}) == 0);  // they left: a body that lags behind is not them
    CHECK(up({{1, spot}}, {{1, spot}}) == 0);       // our own Link is no other player
    CHECK(up({}, {}) == 0);                         // solo
}
