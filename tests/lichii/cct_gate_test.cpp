// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 phase B: a boss copy's CCT move state has one writer, its owner (coop_cct_gate.h): the table
// the change's wrap (Hookshot wrap 63) asks, and the rule it applies (CoopMoveState::CopyRefuses).
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "coop_cct_gate.h"
#include "coop_move_state.h"

namespace {
constexpr std::uint64_t kPg = 0x1234'5000;    // Phantom Ganon's copy
constexpr std::uint64_t kHand = 0x1234'9000;  // another copy (a part)
constexpr std::uint64_t kOther = 0x5555'0000; // an actor never handed in (our own boss, Link, an enemy)

struct Fresh {
    Fresh() {
        CoopCctGate::TheTable().SetOn(true);
        CoopCctGate::TheTable().Update({});
        CoopCctGate::TheTable().Clear();
    }
    ~Fresh() {
        CoopCctGate::TheTable().SetOn(true);
        CoopCctGate::TheTable().Update({});
        CoopCctGate::TheTable().Clear();
    }
};
}  // namespace

TEST_CASE("design-boss-rally-0151 P-B: the rule: a gated copy's own ask for another state than its owner's is refused") {
    // owner 0 (floor), the copy's own knock-down asks 1 (the fall): refused.
    CHECK(CoopMoveState::CopyRefuses(0, 1, false, false));
    // our own put (inside the module's call) always passes.
    CHECK_FALSE(CoopMoveState::CopyRefuses(0, 1, true, false));
    // a copy made ours (lifted) runs its own asks.
    CHECK_FALSE(CoopMoveState::CopyRefuses(0, 1, false, true));
    // its own ask for its owner's state is harmless: passes.
    CHECK_FALSE(CoopMoveState::CopyRefuses(2, 2, false, false));
    // an owner's state the game has no slot for gates nothing.
    CHECK_FALSE(CoopMoveState::CopyRefuses(3, 1, false, false));
    // a mirror boss is never handed in (each game's own body).
    CHECK_FALSE(CoopMoveState::CopyFollowsOwner("Enemy_MiddleBoss_DarkLink"));
    CHECK(CoopMoveState::CopyFollowsOwner("Enemy_DungeonBoss_PhantomGanon"));
}

TEST_CASE("design-boss-rally-0151 P-B (review R3): a refused ask leaves the node done, as the function's own end") {
    for (const std::uint32_t was : {0u, 0x12345u, 0x3fffffffu, 0xc0000000u, 0x40000007u, 0xffffffffu}) {
        const std::uint32_t w = CoopMoveState::DoneWord(was);
        CHECK(CoopMoveState::Done(w));
        CHECK((w & 0x3fffffffu) == (was & 0x3fffffffu));  // (the low 30 bits kept, as bfxil does)
    }
}

TEST_CASE("design-boss-rally-0151 P-B: the table: handed in, refused, counted, lifted, gone") {
    Fresh fresh;
    CoopCctGate::Table& t = CoopCctGate::TheTable();
    CHECK_FALSE(t.Refuse(kPg, 1, false));  // (nothing gated: one load)
    CHECK(t.Update({{kPg, 0}, {kHand, 2}}) == 2);
    CHECK(t.Refuse(kPg, 1, false));
    CHECK_FALSE(t.Refuse(kPg, 0, false));
    CHECK_FALSE(t.Refuse(kPg, 1, true));       // (our put)
    CHECK(t.Refuse(kHand, 0, false));
    CHECK_FALSE(t.Refuse(kOther, 1, false));   // (not a gated copy)
    std::vector<CoopCctGate::Refused> counts = t.Counts();
    REQUIRE(counts.size() == 2);
    for (const auto& r : counts) {
        CHECK(r.count == 1);
        CHECK(r.last == (r.actor == kPg ? 1u : 0u));
    }
    CHECK(t.RefusedTotal() >= 2);
    // The owner's state changes: the copy follows the new one.
    t.Update({{kPg, 1}, {kHand, 2}});
    CHECK_FALSE(t.Refuse(kPg, 1, false));
    CHECK(t.Refuse(kPg, 0, false));
    // Made ours (Mover::Release): its own asks run at once, before the next Update.
    CHECK(t.Lift(kPg));
    CHECK_FALSE(t.Refuse(kPg, 0, false));
    CHECK(t.Refuse(kHand, 0, false));  // (the other copy stays gated)
    // Review R4: an Update from older samples that still hands it in keeps the lift (our boss's asks run).
    t.Update({{kPg, 1}, {kHand, 2}});
    CHECK_FALSE(t.Refuse(kPg, 0, false));
    // The next Update without it: gone, its count with it; the lift is dropped.
    CHECK(t.Update({{kHand, 2}}) == 1);
    CHECK_FALSE(t.Refuse(kPg, 0, false));
    CHECK(t.Counts().size() == 1);
    // Handed in again later (a copy again): gated again, counted from 0.
    t.Update({{kHand, 2}, {kPg, 0}});
    CHECK(t.Refuse(kPg, 1, false));
    for (const auto& r : t.Counts()) {
        if (r.actor == kPg) {
            CHECK(r.count == 1);
        }
    }
    // LICHII_COOP_CCT_GATE=0: never refuses.
    t.SetOn(false);
    CHECK_FALSE(t.Refuse(kPg, 1, false));
    t.SetOn(true);
    // A new game: nothing gated.
    t.Clear();
    CHECK(t.Count() == 0);
    CHECK_FALSE(t.Refuse(kHand, 0, false));
    // Review R4: Clear also forgets the lifts, so a copy handed in after it is gated.
    t.Update({{kPg, 0}});
    CHECK(t.Lift(kPg));
    t.Clear();
    t.Update({{kPg, 0}});
    CHECK(t.Refuse(kPg, 1, false));
}

TEST_CASE("design-boss-rally-0151 P-B: a downed copy's own knock-down asks 1 every frame: its state stays its owner's") {
    // The host log of rc-0151-2 (18034..18079): the copy's knock-down module asked NextMoveState 1 every frame and our
    // put took it back to 0 every frame (260 times). Here the game's change as the wrap sees it: the copy's own ask
    // runs only when not refused; the state the CCT is left in each frame is what the draw and the hurt volumes meet.
    Fresh fresh;
    CoopCctGate::Table& t = CoopCctGate::TheTable();
    t.Update({{kPg, 0}});
    std::uint32_t state = 0;
    int frames_in_fall = 0;
    for (int frame = 0; frame < 260; ++frame) {
        if (!t.Refuse(kPg, 1, false)) {
            state = 1;  // (its own ask ran: the fall state)
        }
        frames_in_fall += state == 1 ? 1 : 0;
    }
    CHECK(state == 0);
    CHECK(frames_in_fall == 0);
    REQUIRE(t.Counts().size() == 1);
    CHECK(t.Counts().front().count == 260);
}

TEST_CASE("design-boss-rally-0151 P-B: more copies than slots: the rest are not gated (as before)") {
    Fresh fresh;
    CoopCctGate::Table& t = CoopCctGate::TheTable();
    std::vector<CoopCctGate::Entry> many;
    for (std::uint64_t i = 0; i < CoopCctGate::Table::kSlots + 2; ++i) {
        many.push_back({0x4000'0000 + i * 0x1000, 0});
    }
    CHECK(t.Update(many) == CoopCctGate::Table::kSlots);
    CHECK(t.Refuse(many.front().actor, 1, false));
    CHECK_FALSE(t.Refuse(many.back().actor, 1, false));
}
