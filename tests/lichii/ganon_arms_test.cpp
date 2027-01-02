// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_ganon_arms.h"
#include "coop_ganon_raid.h"

using namespace CoopGanonArms;
namespace P = CoopGanonParts;
using Said = Pair::Said;

namespace {
Pair::Look Arms(std::int32_t left, std::int32_t right, bool on = true, std::uint64_t actor = 0x1000) {
    return {actor, true, left, right, on};
}
constexpr std::uint64_t kOver = kWindowMs + kGraceMs;
}  // namespace

TEST_CASE("ganon arms: the first broken arm waits 20 s for the other one, then it is due to heal, until it is whole") {
    Pair p;
    CHECK(p.See(Arms(0, 0), 0) == Said::nothing);  // (not filled yet)
    CHECK(p.See(Arms(24, 24), 100) == Said::nothing);
    CHECK(p.See(Arms(0, 20), 1000) == Said::broke);
    CHECK(p.First() == P::kLeftHand);
    CHECK(p.TakeLines() == std::vector<std::string>{"Left arm broken! Break the other one!"});
    CHECK(p.See(Arms(0, 6), 1000 + kOver - 1) == Said::nothing);
    CHECK(p.Due(1000 + kOver - 1) == 0);
    CHECK(p.Due(1000 + kOver) == P::kLeftHand);
    CHECK(p.Due(1000 + kOver + 50) == P::kLeftHand);  // (asked again until it is in)
    CHECK(p.See(Arms(12, 6), 1000 + kOver + 100) == Said::healed);
    CHECK(p.TakeLines().size() == 1);
    CHECK(p.Due(1'000'000) == 0);
    // The other one first now: its own 20 s.
    CHECK(p.See(Arms(12, 0), 60'000) == Said::broke);
    CHECK(p.TakeLines() == std::vector<std::string>{"Right arm broken! Break the other one!"});
    CHECK(p.Due(60'000 + kOver - 1) == 0);
    CHECK(p.See(Arms(0, 0), 70'000) == Said::both);
    CHECK(p.Due(1'000'000) == 0);
    CHECK(p.TakeLines().empty());
}

TEST_CASE("ganon arms: nothing heals and nothing is shown alone, and a player who is back has the whole time") {
    Pair p;
    CHECK(p.See(Arms(12, 12, false), 0) == Said::nothing);
    CHECK(p.See(Arms(0, 12, false), 1000) == Said::nothing);
    CHECK(p.See(Arms(0, 12, false), 100'000) == Said::nothing);
    CHECK(p.Due(100'000) == 0);
    CHECK(p.TakeLines().empty());
    CHECK(p.See(Arms(0, 12), 100'050) == Said::nothing);
    CHECK(p.Due(100'000 + kOver - 1) == 0);
    CHECK(p.Due(100'000 + kOver) == P::kLeftHand);
}

TEST_CASE("ganon arms: a retry starts anew, and his next phase ends it") {
    Pair p;
    (void)p.See(Arms(0, 12), 1000);
    CHECK(p.See(Arms(12, 12, true, 0x2000), 5000) == Said::nothing);  // (another body: no "healed")
    CHECK(p.Due(1'000'000) == 0);
    CHECK(p.See(Arms(12, 0, true, 0x2000), 6000) == Said::broke);
    Pair::Look next = Arms(0, 0, true, 0x2000);
    next.arms = false;
    CHECK(p.See(next, 7000) == Said::both);
    CHECK(p.See(next, 8000) == Said::nothing);
}

TEST_CASE("ganon arms: their life grows with the players, alone it is the game's own") {
    CHECK(CoopGanonRaid::ArmPct(0) == 100);
    CHECK(CoopGanonRaid::ArmPct(1) == 100);
    CHECK(CoopGanonRaid::ArmPct(2) == 200);
    for (unsigned n = 3; n <= 16; ++n) CHECK(CoopGanonRaid::ArmPct(n) > CoopGanonRaid::ArmPct(n - 1));
    CHECK(CoopGanonRaid::ArmPct(99) == CoopGanonRaid::ArmPct(16));
}

TEST_CASE("ganon arms: a hit said to his owner is read back, and is no broken arm") {
    for (const std::uint32_t part : {P::kLeftHand, P::kRightHand}) {
        const P::Cut cut{part, 7, 3};
        const auto rec = P::CutRecord(cut);
        const P::Cut back = P::CutOf(P::kBody, rec);
        CHECK(back.part == part);
        CHECK(back.loss == 7);
        CHECK(back.heals == 3);
        CHECK(P::ClaimOf(P::kBody, rec) == 0);
        CHECK(P::CutOf("Enemy_DungeonBoss_Ganon", rec).loss == 0);
        CHECK(P::CutOf(P::kBody, P::Claim(part)).loss == 0);
    }
    CHECK(P::CutOf(P::kBody, CoopHitReplay::kHitTemplate).loss == 0);
}
