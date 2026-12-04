// design-form-grab phase 1: the pure rules (lichii/hook/coop_form_grab.h) and Copies::HoldBack (coop_form_copies.h).
#include <doctest/doctest.h>

#include "../../lichii/hook/coop_form_copies.h"
#include "../../lichii/hook/coop_form_grab.h"

using namespace CoopFormGrab;
namespace proto = coop::protocol;

TEST_CASE("form grab: Held from the Rider's words") {
    RiderRead r;
    CHECK_FALSE(Held(r));
    CHECK_FALSE(HeldRiding(r));
    r.rides_any = true;  // rides something that is no Foe copy (a real ReDead, Morpha's tentacle)
    CHECK_FALSE(Held(r));
    CHECK(HeldRiding(r));
    r.foe_player = 2;
    CHECK(Held(r) == std::optional<std::uint8_t>{2});
    CHECK(HeldRiding(r));
    r.rides_any = false;  // generation -1: rides nothing, whatever the stale record says
    CHECK_FALSE(Held(r));
    CHECK_FALSE(HeldRiding(r));
    RiderRead horse;
    horse.rides_any = true;
    horse.ridden_is_horse = true;  // Epona: no hold
    CHECK_FALSE(HeldRiding(horse));
    // F1: the form starter's read (coop_enemy_forms_game.cpp, solo too): a real ReDead / Like Like / Morpha hold (no
    // Foe copy, no session) refuses; a ridden actor whose name was not read counts as a hold (conservative)
    RiderRead real;
    real.rides_any = true;
    CHECK(HeldRiding(real));
    CHECK_FALSE(Held(real));
}

TEST_CASE("form grab: a held copy is neither placed nor asked") {
    CHECK(StepFor(true).place == false);
    CHECK(StepFor(true).ask == false);
    CHECK(StepFor(false).place);
    CHECK(StepFor(false).ask);
}

TEST_CASE("form grab: the log says each change once, with the frames held") {
    Watch w;
    CHECK_FALSE(w.Step(std::nullopt));
    const auto on = w.Step(2);
    REQUIRE(on);
    CHECK(on->find("held by P2") != std::string::npos);
    for (int i = 0; i < 359; ++i) {
        CHECK_FALSE(w.Step(2));
    }
    CHECK(w.Frames() == 360);
    const auto off = w.Step(std::nullopt);
    REQUIRE(off);
    CHECK(*off == "grab: P2's foe copy let our Link go after 360 frames");
    CHECK_FALSE(w.Step(std::nullopt));
    w.Step(3);
    const auto swap = w.Step(4);  // (one holder to another in one frame: both said)
    REQUIRE(swap);
    CHECK(swap->find("grab: P3's foe copy let our Link go after 1 frames; grab: our Link held by P4") == 0);
}

namespace {
proto::PlayerForm FormOf(std::uint8_t player, std::uint32_t epoch) {
    proto::PlayerForm f;
    f.player_number = player;
    f.on = true;
    f.epoch = epoch;
    f.kind = "Enemy_ReDead";
    f.scene = "S";
    return f;
}
proto::FormMoves MovesOf(std::uint8_t player, std::uint32_t epoch, std::uint32_t from, std::uint32_t to) {
    proto::FormMoves m;
    m.player_number = player;
    m.epoch = epoch;
    m.seq = to;
    for (std::uint32_t s = from; s <= to; ++s) {
        proto::FormMove move;
        move.seq = s;
        move.action.verb = static_cast<std::int32_t>(s);
        m.recent.push_back(move);
    }
    return m;
}
}  // namespace

TEST_CASE("form grab: HoldBack keeps the moves, asks none, then restarts from the newest") {
    CoopFormCopies::Copies c;
    c.Form(FormOf(2, 7), 0);
    c.Moves(MovesOf(2, 7, 1, 3));
    CHECK(c.After(2, 7, 2).moves.size() == 1);  // (normal: seq 3 after 2)
    c.HoldBack(2, true);
    CHECK(c.Held(2));
    CHECK_FALSE(c.Held(3));
    CHECK(c.After(2, 7, 2).moves.empty());
    c.Moves(MovesOf(2, 7, 2, 5));  // walks while holding: kept (newest only), not asked
    CHECK(c.After(2, 7, 2).moves.empty());
    c.HoldBack(2, false);
    CHECK_FALSE(c.Held(2));
    const auto next = c.After(2, 7, 2);
    CHECK(next.restart);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves.front().seq == 5);  // nothing missed while holding is replayed
    c.Moves(MovesOf(2, 7, 4, 6));
    const auto later = c.After(2, 7, 5);
    CHECK_FALSE(later.restart);
    REQUIRE(later.moves.size() == 1);
    CHECK(later.moves.front().seq == 6);
    c.HoldBack(9, true);  // (a player never heard: nothing)
    CHECK_FALSE(c.Held(9));
}
