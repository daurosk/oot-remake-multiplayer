// SPDX-License-Identifier: GPL-3.0-or-later
// boss-group-hits: half of the players hit a boss at every opening, everyone at the last (coop_boss_group.h).
#include "../../lichii/hook/coop_boss_group.h"

#include <doctest/doctest.h>

#include <bit>
#include <tuple>
#include <string>
#include <vector>

#include "../../lichii/hook/coop_boss_down.h"

using CoopBossGroup::Counter;

namespace {
constexpr const char* kGohma = "Enemy_DungeonBoss_Gohma";
constexpr const char* kDodongo = "Enemy_DungeonBoss_Dodongo";
constexpr std::uint64_t kActor = 0x1000;

// One game's boss, its counter and its down limit, as the object walk runs them.
struct Fight {
    const char* boss = kGohma;
    Counter counter;
    CoopBossDown::Budget budget;
    std::uint16_t up = 0x000F;  // players 1 to 4
    std::int32_t life = 21;
    std::int32_t max = 21;
    bool down = false;
    bool ours = true;
    bool on = true;
    std::uint64_t now = 100'000;

    void See() {
        now += 100;
        if (ours) counter.Fit(boss, up, now);
        CoopBossDown::Budget::Look look;
        look.actor = kActor;
        look.life = life;
        look.max = max;
        look.down = down;
        look.ours = ours;
        look.others = on && std::popcount(up) >= 2;
        look.again =
            counter.See(boss, {kActor, life, max, down, false, CoopBossDown::FinalAt(boss, life), ours, on && down}, now);
        look.too_few = !counter.Enough(boss, now);
        budget.See(boss, look, now);
    }
    void Down() {
        down = true;
        See();
    }
    void Up() {
        down = false;
        See();
        now += CoopBossDown::kDownGapMs;
        See();
    }
    void Hit(std::uint8_t player, std::int32_t hurt) {
        counter.Hit(boss, player, hurt > 0, now);
        // (the Life step asks the budget only while it guards him)
        life -= budget.Guarded() == kActor ? budget.Step(kActor, life, hurt, counter.Enough(boss, now)) : hurt;
        See();
    }
};
}  // namespace

TEST_CASE("boss group: half rounded up, everyone at the last opening") {
    CHECK(CoopBossGroup::Need(2, false) == 1);
    CHECK(CoopBossGroup::Need(3, false) == 2);
    CHECK(CoopBossGroup::Need(5, false) == 3);
    CHECK(CoopBossGroup::Need(16, false) == 8);
    CHECK(CoopBossGroup::Need(5, true) == 5);
}

TEST_CASE("boss group: too few hits, the opening comes again and the hits stay counted") {
    Fight f;
    f.See();
    f.Down();
    f.Hit(1, 30);
    CHECK(f.life == 14);
    f.Up();
    f.Down();  // 1/2 only: nothing more is taken
    f.Hit(1, 30);
    CHECK(f.life == 14);
    f.Hit(2, 1);  // 2/2
    f.Up();
    f.Down();  // the next share
    f.Hit(3, 30);
    f.Hit(4, 30);
    CHECK(f.life == 7);
    f.Up();
    f.Down();  // the last one: everyone
    for (const std::uint8_t p : {1, 2, 3}) f.Hit(p, 30);
    CHECK(f.life == 1);
    f.Up();
    f.Hit(1, 30);  // a stray hit between two downs
    CHECK(f.life == 1);
    f.Down();
    f.Hit(1, 30);
    CHECK(f.life == 1);
    f.Hit(4, 30);  // only who missed has to
    CHECK(f.life <= 0);
}

TEST_CASE("boss group: downed and gone players are not waited for") {
    Fight f;
    f.life = 7;
    f.Down();
    for (const std::uint8_t p : {1, 2, 3}) f.Hit(p, 30);
    CHECK(f.life == 1);
    f.up = 0x0007;
    f.See();
    f.Hit(1, 30);
    CHECK(f.life <= 0);
}

// No boss may become unkillable: at the last opening the others go down or leave, one by one or all but one.
TEST_CASE("boss group: at every boss's last opening, those who go down or leave mid-fight are not waited for") {
    std::vector<const CoopBossDown::Limit*> bosses{&CoopBossDown::kPhantomGanon, &CoopBossDown::kGanondorf};
    for (const CoopBossDown::Limit& limit : CoopBossDown::kRest) bosses.push_back(&limit);
    for (const CoopBossDown::Limit* limit : bosses) {
        for (const std::uint16_t left : {std::uint16_t{0x000D}, std::uint16_t{0x0001}}) {  // one gone, one player left
            const std::string name(limit->boss);
            CAPTURE(name);
            CAPTURE(left);
            Fight f;
            f.boss = name.c_str();
            f.life = limit->down_life;
            f.max = 100;
            f.Down();
            for (int i = 0; i < 6; ++i) f.See();  // (past kSettleMs, for a boss whose opening hit does not count)
            const auto hit = [&f](std::uint8_t p) {
                f.counter.Hit(f.boss, p, false, f.now);  // (King Dodongo: the bomb eaten takes no life)
                f.Hit(p, 100);
            };
            hit(1);  // the others are still up and have not hit
            f.up = left;
            f.See();
            for (std::uint8_t p = 1; p <= 4; ++p) {
                if ((left >> (p - 1) & 1) != 0 && f.life > 0) hit(p);
            }
            CHECK(f.life <= 0);
        }
    }
}

TEST_CASE("boss group: King Dodongo counts the bombs he ate, not the swords") {
    Fight f;
    f.boss = kDodongo;
    f.life = f.max = 24;
    f.up = 0x0003;
    f.See();
    f.counter.Hit(kDodongo, 2, false, f.now);  // the bomb that brings him down comes first
    f.Down();
    CHECK(f.counter.Out(kDodongo)->done == 0x0002);
    f.life = 4;
    f.Up();
    f.Down();
    f.Hit(1, 30);
    CHECK(f.life == 1);
    f.Up();
    for (const std::uint8_t p : {1, 2}) {
        f.counter.Hit(kDodongo, p, false, f.now);
        f.Down();
        if (p == 1) f.Up();
    }
    f.Hit(1, 30);
    CHECK(f.life <= 0);
}

TEST_CASE("boss group: alone, and with the option off, he is the game's own") {
    Fight alone;
    alone.up = 0x0001;
    alone.Down();
    alone.Hit(1, 30);
    CHECK(alone.life <= 0);
    CHECK_FALSE(alone.counter.Out(kGohma));
    Fight off;
    off.on = false;
    off.Down();
    off.Hit(1, 30);
    CHECK(off.life <= 0);
    CHECK_FALSE(off.counter.Out(kGohma));
    CHECK(off.counter.TakeLines().empty());
}

TEST_CASE("boss group: a new owner goes on with the count, a new body starts anew") {
    Fight a, b;
    b.ours = false;
    a.life = b.life = 7;
    a.Down();
    a.Hit(1, 30);
    a.Hit(3, 30);
    b.counter.In(kGohma, *a.counter.Out(kGohma));
    b.Down();
    b.life = a.life;
    b.counter.Hit(kGohma, 2, true, b.now);  // our own hit on the copy, just before he is ours
    b.ours = true;
    b.See();
    CHECK(b.counter.Out(kGohma)->done == 0x0007);
    b.Hit(4, 30);
    CHECK(b.life <= 0);
    b.down = false;
    b.life = 21;
    b.See();
    CHECK_FALSE(b.counter.Out(kGohma));
}

TEST_CASE("boss group: a player whose hits never count is waited for some tries, then the boss can die") {
    Fight f;
    f.life = 7;
    f.Down();
    for (int tries = 0; tries < CoopBossGroup::kLetOffTries; ++tries) {
        for (const std::uint8_t p : {1, 2, 3}) f.Hit(p, 30);
        CHECK(f.life == 1);
        f.Up();
        f.Down();
    }
    f.Hit(1, 30);  // player 4 is still up
    CHECK(f.life <= 0);
    Fight half;  // the first opening too: 1 of 2 only
    half.See();
    half.Down();
    for (int tries = 0; tries <= CoopBossGroup::kLetOffTries; ++tries) {
        half.Hit(1, 30);
        CHECK(half.life == 14);
        half.Up();
        half.Down();
    }
    half.Hit(1, 30);
    CHECK(half.life == 7);
    CHECK_FALSE(half.counter.Enough(kGohma, half.now));  // the next opening waits again
}

TEST_CASE("boss group: Ganon's last opening is all in the same down, one miss and all go again") {
    Fight f;
    f.boss = "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
    f.up = 0x0007;
    f.life = 6;
    f.max = 18;
    f.Down();
    f.Hit(1, 30);
    f.Hit(2, 30);
    f.Up();
    f.Down();
    CHECK(f.counter.Out(f.boss)->done == 0);
    f.Hit(3, 30);
    CHECK(f.life == 1);
    f.Up();
    f.Down();
    f.Hit(1, 30);
    f.Hit(2, 30);
    CHECK(f.life == 1);
    f.Hit(3, 30);
    CHECK(f.life <= 0);
}

TEST_CASE("boss group: the first Ganon has no last opening, half is enough") {
    Fight f;
    f.boss = "Enemy_DungeonBoss_Ganon";
    f.life = 10;
    f.max = 36;
    f.Down();
    CHECK_FALSE(f.counter.Out(f.boss)->last());
    f.Hit(1, 30);
    CHECK(f.life == 1);
    f.Hit(2, 30);
    CHECK(f.life <= 0);
}

TEST_CASE("boss group: the ball sent back at Ganondorf is no hit of his opening, an arrow in it is") {
    Fight f;
    const char* boss = "Enemy_DungeonBoss_Ganondorf";
    f.counter.Fit(boss, 0x0003, f.now);
    f.counter.Hit(boss, 1, false, f.now);
    const auto see = [&] { f.counter.See(boss, {kActor, 40, 70, true, false, false, true, true}, f.now); };
    see();
    f.counter.Hit(boss, 1, false, f.now + 100);
    CHECK(f.counter.Out(boss)->done == 0);
    f.now += CoopBossGroup::kSettleMs;
    see();
    f.counter.Hit(boss, 2, false, f.now);
    CHECK(f.counter.Out(boss)->done == 0x0002);
}

TEST_CASE("boss group: who joined between two downs and takes him over keeps the count") {
    Fight f;
    f.life = 7;  // the last opening
    f.ours = false;
    f.See();
    f.counter.In(kGohma, {coop::protocol::BossGroup::kLast, 3, 0x0007, 0x000F});
    f.See();
    f.ours = true;
    f.See();
    f.Down();
    CHECK_FALSE(f.counter.Enough(kGohma, f.now));
    f.Hit(4, 1);
    CHECK(f.counter.Enough(kGohma, f.now));
}

// Phantom Ganon (the ball sent back is no hit) and the fused Twinrova: the last opening waits as the others' does.
TEST_CASE("boss group: Phantom Ganon's and Twinrova's last opening waits for everyone") {
    for (const char* boss : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Twinrova"}) {
        CAPTURE(boss);
        const auto last_down = [boss](Fight& f, std::uint16_t up) {
            f.boss = boss;
            f.up = up;
            f.life = 14;
            f.max = 48;
            f.Down();
            for (int i = 0; i < 6; ++i) f.See();  // (past kSettleMs)
        };
        const auto next_down = [](Fight& f) {
            f.Up();
            f.Down();
            for (int i = 0; i < 6; ++i) f.See();
        };
        Fight f;
        last_down(f, 0x0007);
        REQUIRE(f.counter.Out(boss));
        CHECK(f.counter.Out(boss)->last());
        f.Hit(1, 30);
        f.Hit(2, 30);
        CHECK(f.life == 1);
        f.Up();
        f.Hit(1, 30);  // a stray hit between two downs
        CHECK(f.life == 1);
        next_down(f);
        f.Hit(1, 30);
        CHECK(f.life == 1);
        f.Hit(3, 30);  // only who missed has to
        CHECK(f.life <= 0);

        Fight off_tries;  // player 2 is up and never hits
        last_down(off_tries, 0x0003);
        for (int tries = 0; tries < CoopBossGroup::kLetOffTries; ++tries) {
            off_tries.Hit(1, 30);
            CHECK(off_tries.life == 1);
            next_down(off_tries);
        }
        off_tries.Hit(1, 30);
        CHECK(off_tries.life <= 0);

        Fight left;  // player 2 goes down, leaves or opens a menu
        last_down(left, 0x0003);
        left.Hit(1, 30);
        CHECK(left.life == 1);
        left.up = 0x0001;
        left.See();
        left.Hit(1, 30);
        CHECK(left.life <= 0);

        Fight alone;
        last_down(alone, 0x0001);
        alone.Hit(1, 30);
        CHECK(alone.life <= 0);
        CHECK_FALSE(alone.counter.Out(boss));

        Fight off;  // the host's option
        off.on = false;
        last_down(off, 0x0003);
        off.Hit(1, 30);
        CHECK(off.life <= 0);
        CHECK_FALSE(off.counter.Out(boss));
    }
}

TEST_CASE("boss group: Phantom Ganon's ball sent back is no hit of his opening, Twinrova's blast is one of hers") {
    for (const bool phantom : {true, false}) {
        CAPTURE(phantom);
        Fight f;
        f.boss = phantom ? "Enemy_DungeonBoss_PhantomGanon" : "Enemy_DungeonBoss_Twinrova";
        f.up = 0x0003;
        f.life = 14;
        f.max = 48;
        f.See();
        f.counter.Hit(f.boss, 2, false, f.now);  // what brings the boss down
        f.Down();
        REQUIRE(f.counter.Out(f.boss));
        CHECK(f.counter.Out(f.boss)->done == (phantom ? 0x0000 : 0x0002));
        for (int i = 0; i < 6; ++i) f.See();
        f.Hit(1, 30);
        CHECK((f.life == 1) == phantom);  // (she has had both players' hits)
        if (phantom) {
            f.Hit(2, 30);
            CHECK(f.life <= 0);
        }
    }
}

TEST_CASE("boss group: the banner says how many have hit") {
    Fight f;
    f.life = 7;
    f.Down();
    f.Hit(1, 1);
    f.Hit(1, 1);
    f.Hit(2, 1);
    const auto lines = f.counter.TakeLines();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "Queen Gohma: 1/4 (everyone must hit)");
    CHECK(lines[1] == "Queen Gohma: 2/4 (everyone must hit)");
}
