// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the play-test phase order (lichii/hook/coop_boss_phase.h, the test line "bossphase ACTOR N").
#include <doctest/doctest.h>

#include <string>

#include "coop_boss_phase.h"

using namespace CoopBossPhase;

namespace {
constexpr char kPg[] = "Enemy_DungeonBoss_PhantomGanon";
View Ours(std::int32_t life, std::int32_t key, std::string out = {}) {
    View v;
    v.here = true;
    v.owner = 1;
    v.self = 1;
    v.life = life;
    v.max = 42;
    v.key = key;
    v.out_of_reach = std::move(out);
    return v;
}
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
}  // namespace

TEST_CASE("bossphase: Phantom Ganon is the one row, its key off is the ball half") {
    const Row* row = RowOf(kPg);
    REQUIRE(row != nullptr);
    CHECK(row->phases == 2);
    CHECK(PhaseOf(*row, 1) == 1);
    CHECK(PhaseOf(*row, 0) == 2);
    CHECK(RowOf("Enemy_Test") == nullptr);
    CHECK(LifeBeforeHit(42) == 16);
    CHECK(LifeBeforeHit(0) == 2);
}

TEST_CASE("bossphase: life is put low, the hit waits for the open moment, the change is read back") {
    Order o{kPg, 2, 7};
    Step s = Next(o, Ours(42, 1, "he rides inside a painting"), 1'000'000);
    CHECK(s.what == Do::lower);
    CHECK(s.life == 16);
    // the write is not asked again within a second
    CHECK(Next(o, Ours(42, 1), 1'100'000).what == Do::wait);
    s = Next(o, Ours(16, 1, "he rides inside a painting"), 1'200'000);
    CHECK(s.what == Do::wait);
    CHECK(Has(s.say, "waiting: he rides"));
    CHECK(Next(o, Ours(16, 1, "he rides inside a painting"), 1'300'000).say.empty());  // said once
    s = Next(o, Ours(16, 1), 5'000'000);
    CHECK(s.what == Do::hit);
    CHECK(o.hits == 1);
    // his reaction runs: no second hit meanwhile, also when he could be hit
    s = Next(o, Ours(15, 1), 6'000'000);
    CHECK(s.what == Do::wait);
    CHECK(s.say.empty());
    s = Next(o, Ours(15, 0), 8'000'000);
    CHECK(s.what == Do::end);
    CHECK(Has(s.say, "done: was phase 1, asked 2, is 2"));
    CHECK(Has(s.say, "IsFlyingBattleEnv=0"));
    CHECK(Has(s.say, "1 hit,"));
}

TEST_CASE("bossphase: a boss at life 1 is raised to 2 first, so the hit leaves it alive") {
    Order o{kPg, 2, 1};
    const Step s = Next(o, Ours(1, 1), 1'000'000);
    CHECK(s.what == Do::raise);
    CHECK(s.life == 2);
    CHECK(Next(o, Ours(2, 1), 1'500'000).what == Do::hit);
}

TEST_CASE("bossphase: a low life is kept, a hit with no change is given again, three and it is refused") {
    Order o{kPg, 2, 1};
    CHECK(Next(o, Ours(9, 1), 1'000'000).what == Do::hit);
    CHECK(Next(o, Ours(8, 1), 1'000'000 + kReactUs - 1).what == Do::wait);
    CHECK(Next(o, Ours(8, 1), 1'000'000 + kReactUs).what == Do::hit);
    CHECK(Next(o, Ours(7, 1), 1'000'000 + 2 * kReactUs).what == Do::hit);
    const Step s = Next(o, Ours(6, 1), 1'000'000 + 3 * kReactUs);
    CHECK(s.what == Do::end);
    CHECK(Has(s.say, "refused: its hits made no change"));
}

TEST_CASE("bossphase: refused with the reason: unknown boss, bad phase, none here, another game's, no way back") {
    Order unknown{"Enemy_Test", 2, 1};
    CHECK(Has(Next(unknown, Ours(4, 1), 1).say, "refused: no phase change known"));
    Order bad{kPg, 3, 1};
    CHECK(Has(Next(bad, Ours(4, 1), 1).say, "refused: it has phases 1 to 2"));
    Order gone{kPg, 2, 1};
    CHECK(Has(Next(gone, View{}, 1).say, "refused: none here with a life"));
    Order theirs{kPg, 2, 1};
    View copy = Ours(42, 1);
    copy.owner = 2;
    copy.key.reset();
    const Step t = Next(theirs, copy, 1);
    CHECK(t.what == Do::end);
    CHECK(Has(t.say, "refused: P2's game owns it: type the line there"));
    View unshared = Ours(42, 1);
    unshared.owner = 0;
    Order none{kPg, 2, 1};
    CHECK(Has(Next(none, unshared, 1).say, "not shared yet"));
    Order back{kPg, 1, 1};
    CHECK(Has(Next(back, Ours(10, 0), 1).say, "refused: no way back"));
    Order there{kPg, 2, 1};
    CHECK(Has(Next(there, Ours(10, 0), 1).say, "already there: was phase 2, asked 2, is 2"));
}

TEST_CASE("bossphase: a key never read, or no open moment in two minutes, ends the order") {
    Order o{kPg, 2, 1};
    View v = Ours(10, 1);
    v.key.reset();
    CHECK(Next(o, v, 1'000'000).what == Do::wait);
    CHECK(Has(Next(o, v, 1'000'000 + kReadUs).say, "refused: its phase is not read"));
    Order shut{kPg, 2, 1};
    CHECK(Next(shut, Ours(10, 1, "in a painting"), 1'000'000).what == Do::wait);
    const Step s = Next(shut, Ours(10, 1, "in a painting"), 1'000'001 + kOrderUs);
    CHECK(s.what == Do::end);
    CHECK(Has(s.say, "refused: no open moment (in a painting)"));
}

TEST_CASE("bossphase: the watch says a listed boss's phase change once, in the owner's game and a copy's") {
    Watch w;
    CHECK_FALSE(w.Seen(0x10, kPg, 1, 1));
    CHECK_FALSE(w.Seen(0x10, kPg, 1, 1));
    CHECK_FALSE(w.Seen(0x10, kPg, std::nullopt, 1));
    const auto line = w.Seen(0x10, kPg, 0, 1);
    REQUIRE(line);
    CHECK(*line == "boss phase: Enemy_DungeonBoss_PhantomGanon (owner P1) phase 1 -> 2 (IsFlyingBattleEnv=0)");
    CHECK_FALSE(w.Seen(0x10, kPg, 0, 1));
    CHECK_FALSE(w.Seen(0x20, "Enemy_Test", 0, 1));
}
