// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <vector>

#include "coop_enemy_forms.h"
#include "coop_form_copies.h"
#include "coop_hv_life.h"
#include "coop_hv_spirit.h"
#include "coop_hv_spirit_game.h"

namespace {

namespace sp = CoopHvSpirit;
namespace action = CoopEnemyForms::action;

CoopDbno::Teammate Hero(std::uint8_t number, float x) {
    CoopDbno::Teammate t;
    t.number = number;
    t.in_game = true;
    t.scene = "Field";
    t.position = CoopDbno::Vec3{x, 0.0f, 0.0f};
    return t;
}

sp::Input At(std::uint64_t now_ms, const std::vector<CoopDbno::Teammate>& heroes) {
    sp::Input in;
    in.now_ms = now_ms;
    in.villain = true;
    in.free = true;
    in.hop_wait_ms = 3000;
    in.heroes = heroes;
    in.scene = "Field";
    return in;
}

}  // namespace

TEST_CASE("hv spirit: starts beside the nearest Hero, and not again when beside one") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 90.0f), Hero(3, 40.0f)};
    sp::Spirit s;
    CHECK(s.Step(At(0, heroes)).hop_to == 3);
    CHECK(s.Step(At(16, heroes)).hop_to == 0);  // asked once
    auto in = At(100, heroes);
    in.moved = false;  // refused (the Hero is busy): again after a short wait
    CHECK(s.Step(in).hop_to == 0);
    CHECK(s.Step(At(100 + sp::kRetryMs, heroes)).hop_to == 3);
    // Thrown out of an enemy next to a Hero: nothing to move.
    const std::vector<CoopDbno::Teammate> near{Hero(2, 5.0f)};
    auto out_of = At(9000, near);
    out_of.thrown_out = true;
    CHECK(s.Step(out_of).hop_to == 0);
    CHECK(s.At() == 2);
}

TEST_CASE("hv spirit: alone in a boss room, a Hero just outside the door still moves it out") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 5.0f)};
    sp::Spirit s;
    CHECK(s.Step(At(0, heroes)).hop_to == 0);  // beside: nothing to move
    auto in = At(100, heroes);
    in.boss_room_alone = true;
    CHECK(s.Step(in).hop_to == 2);
}

TEST_CASE("hv spirit: the button cycles the Heroes, with the host's wait") {
    std::vector<CoopDbno::Teammate> heroes{Hero(4, 2.0f), Hero(2, 50.0f), Hero(3, 60.0f)};
    heroes[2].state = CoopDbno::State::downed;  // a downed Hero is passed over
    sp::Spirit s;
    s.Step(At(0, heroes));
    CHECK(s.At() == 4);
    const auto press = [&](std::uint64_t now) {
        auto in = At(now, heroes);
        in.button = true;
        const sp::Output out = s.Step(in);
        s.Step(At(now + 16, heroes));  // let go
        return out;
    };
    CHECK(press(1000).hop_to == 2);  // wraps to the lowest number
    const sp::Output early = press(2000);
    CHECK(early.hop_to == 0);
    CHECK(early.wait_ms == 2000);
    CHECK(press(4000).hop_to == 4);
    auto zero = At(4100, heroes);
    zero.button = true;
    zero.hop_wait_ms = 0;  // the host set no wait
    CHECK(s.Step(zero).hop_to == 2);
}

TEST_CASE("hv spirit: one press leaves an enemy, held on it hops to the nearest Hero") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 30.0f), Hero(3, 80.0f)};
    sp::Spirit s;
    const auto step = [&](std::uint64_t now, bool button, bool formed) {
        auto in = At(now, heroes);
        in.button = button;
        in.formed = formed;
        return s.Step(in);
    };
    step(0, false, true);
    CHECK(step(100, true, true).release);
    CHECK(step(200, true, false).hop_to == 0);
    CHECK(step(100 + sp::kHoldMs, true, false).hop_to == 2);
    // A short press leaves and stays; the next press hops at once (no wait after leaving).
    step(2000, false, true);
    CHECK(step(2100, true, true).release);
    CHECK(step(2200, false, false).hop_to == 0);
    CHECK(step(2300, true, false).hop_to == 3);
}

TEST_CASE("hv spirit: no leave within 3 s of a hit on the enemy") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 30.0f)};
    sp::Spirit s;
    auto in = At(10000, heroes);
    in.formed = true;
    in.button = true;
    in.hit_at_ms = 9000;
    const auto out = s.Step(in);
    CHECK_FALSE(out.release);
    CHECK(out.wait_ms == 2000);
    in.button = false;
    s.Step(in);
    in.now_ms = 12000;
    in.button = true;
    CHECK(s.Step(in).release);
}

TEST_CASE("hv spirit: a fall costs no life and goes back to a Hero") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 4.0f)};
    sp::Spirit s;
    auto in = At(0, heroes);
    in.life = 12;
    s.Step(in);
    const std::vector<CoopDbno::Teammate> far{Hero(2, 70.0f)};
    in = At(500, far);
    in.life = 8;  // the fall's damage
    in.free = false;
    const sp::Output hurt = s.Step(in);
    CHECK(hurt.set_life == 12);
    CHECK(hurt.hop_to == 0);  // not while the game is still putting Link back
    in = At(900, far);
    in.life = 12;
    CHECK(s.Step(in).hop_to == 2);
    // A Hero stays a Hero's business: a player who is not a Villain is never moved.
    in = At(1000, far);
    in.villain = false;
    in.void_out = true;
    CHECK(s.Step(in).hop_to == 0);
}

TEST_CASE("hv spirit: A reaches climbs and crawls only") {
    CHECK(sp::AReachesGame(action::kClimb));
    CHECK(sp::AReachesGame(action::kCrawl));
    CHECK_FALSE(sp::AReachesGame(action::kOpenDoor));  // flown through, never opened
    CHECK_FALSE(sp::AReachesGame(action::kOpenShutter));
    CHECK_FALSE(sp::AReachesGame(action::kTalk));
    CHECK_FALSE(sp::AReachesGame(action::kOpen));      // a chest
    CHECK_FALSE(sp::AReachesGame(action::kOpenForEvent));
    CHECK_FALSE(sp::AReachesGame(action::kNone));      // a roll
}

TEST_CASE("hv spirit: flies along the camera, X up and B down") {
    // The camera looks down -Z: forward on the stick goes -Z, right goes +X.
    const CoopDbno::Vec3 ahead = sp::Velocity(0.0f, 1.0f, 0.0f, -1.0f, true, false);
    CHECK(ahead[2] == doctest::Approx(-sp::kFlyMps));
    CHECK(ahead[1] == doctest::Approx(sp::kRiseMps));
    CHECK(sp::Velocity(1.0f, 0.0f, 0.0f, -1.0f, false, false)[0] == doctest::Approx(sp::kFlyMps));
    const CoopDbno::Vec3 still = sp::Velocity(0.1f, 0.0f, 0.0f, -1.0f, true, true);
    CHECK(still[0] == 0.0f);
    CHECK(still[1] == 0.0f);
}

TEST_CASE("hv spirit: flies through a door, either way, and a boss door only after a Hero") {
    sp::Door door;
    door.foot = {10.0f, 0.0f, 20.0f};
    door.face_x = 1.0f;
    door.face_z = 0.0f;
    const CoopDbno::Vec3 at{9.0f, 1.0f, 20.5f};
    const CoopDbno::Vec3 in{5.0f, 0.0f, 0.0f};
    const auto through = sp::PassDoor(door, at, in, false);
    REQUIRE(through);
    CHECK((*through)[0] == doctest::Approx(10.0f + sp::kDoorOutM));
    CHECK((*through)[1] == 1.0f);
    CHECK((*through)[2] == doctest::Approx(20.5f));
    CHECK_FALSE(sp::PassDoor(door, *through, in, false));  // flying on: not back again
    const auto back = sp::PassDoor(door, {11.0f, 1.0f, 20.5f}, {-5.0f, 0.0f, 0.0f}, false);
    REQUIRE(back);
    CHECK((*back)[0] == doctest::Approx(10.0f - sp::kDoorOutM));
    CHECK_FALSE(sp::PassDoor(door, at, {0.0f, 0.0f, 5.0f}, false));             // along it
    CHECK_FALSE(sp::PassDoor(door, {9.0f, 1.0f, 23.0f}, in, false));            // the wall beside it
    CHECK_FALSE(sp::PassDoor(door, {9.0f, 6.0f, 20.0f}, in, false));            // the wall over it
    door.boss = true;
    CHECK_FALSE(sp::PassDoor(door, at, in, false));
    CHECK(sp::PassDoor(door, at, in, true));
}

TEST_CASE("hv spirit: in a boss room with no Hero it goes back to one") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 70.0f)};
    sp::Spirit s;
    CHECK(s.Step(At(0, heroes)).hop_to == 2);
    auto moved = At(100, heroes);
    moved.moved = true;
    s.Step(moved);
    auto in = At(5000, heroes);
    in.boss_room_alone = true;
    CHECK(s.Step(in).hop_to == 2);
    in.now_ms = 5016;
    CHECK(s.Step(in).hop_to == 0);  // asked once
}

TEST_CASE("heroes villains: a possessed enemy has its life in force plus the bonus, never less") {
    // Life 8 of max 8, difficulty 150%, bonus 100%.
    CHECK(CoopHvLife::FormLife(8, 8, 100, 150) == 24);
    CHECK(CoopHvLife::FormLife(8, 8, 0, 150) == 12);  // no bonus: still what the plain enemy takes
    CHECK(CoopHvLife::FormLife(4, 8, 100, 100) == 12);
    CHECK(CoopHvLife::BackLife(24, 8, 150) == 8);  // the bonus is spent first
    CHECK(CoopHvLife::BackLife(13, 8, 150) == 8);
    CHECK(CoopHvLife::BackLife(6, 8, 150) == 4);
    CHECK(CoopHvLife::BackLife(0, 8, 150) == 1);
    CHECK(CoopHvLife::BackLife(CoopHvLife::FormLife(3, 3, 0, 150), 3, 150) == 3);  // take and leave changes nothing
    CHECK(CoopHvLife::BackLife(CoopHvLife::FormLife(1, 1, 0, 50), 1, 50) == 1);
}

// --- The spirit's glue: its pure parts (coop_hv_spirit_game.h, coop_form_copies.h) ---

TEST_CASE("hv spirit glue: the pad keeps the sticks, ZL and pause, A only when the game's A crawls or climbs") {
    namespace g = CoopHvSpiritGame;
    namespace pad = CoopEnemyFormsGame::pad;
    const std::uint64_t all = pad::a | pad::b | pad::x | pad::y | pad::l | pad::r | pad::zl | pad::zr | pad::plus |
                              pad::minus | pad::down | pad::stick_l | pad::stick_r | pad::stick_l_dirs |
                              pad::stick_r_dirs;
    const std::uint64_t passed = pad::zl | pad::plus | pad::minus | pad::stick_r | pad::stick_l_dirs | pad::stick_r_dirs;
    CHECK(g::SpiritPad(all, false) == passed);
    CHECK(g::SpiritPad(all, true) == (passed | pad::a));
    const auto asks = g::AsksOf(pad::x | pad::stick_l);
    CHECK(asks.up);
    CHECK_FALSE(asks.down);
    CHECK(asks.hop);
    CHECK(g::AsksOf(pad::b).down);
}

TEST_CASE("hv spirit glue: doors from the walk's names and the actor's facing") {
    namespace g = CoopHvSpiritGame;
    CHECK(g::DoorCandidate("Obj_DoorShutter"));
    CHECK(g::DoorCandidate("Obj_SwitchShutter_A"));
    CHECK_FALSE(g::DoorCandidate("Enemy_Stalchild"));
    CHECK_FALSE(g::DoorCandidate("Obj_Do"));
    CHECK(g::BossDoor("Obj_DoorBoss"));
    CHECK_FALSE(g::BossDoor("Obj_DoorShutter"));
    const std::array<float, 9> facing_x{0, 0, 2, 0, 1, 0, 0, 0, 0};
    const auto d = g::DoorOf({1, 2, 3}, facing_x, false);
    REQUIRE(d);
    CHECK(d->face_x == doctest::Approx(1.0f));
    CHECK(d->face_z == doctest::Approx(0.0f));
    CHECK(d->foot[1] == doctest::Approx(2.0f));
    CHECK_FALSE(g::DoorOf({0, 0, 0}, std::array<float, 9>{}, false));
}

TEST_CASE("hv spirit glue: a spirit's kind shows the fairy, 1 m up, never a Foe") {
    namespace fc = CoopFormCopies;
    CHECK(fc::CopyActorFor(fc::kSpiritKind, true, {"CoopSpiritFairy"}) == std::optional<std::string>("CoopSpiritFairy"));
    // hv-night rows 1/16/R1: a pack without the fairy asks nothing (the Link copy stays shown, no create timing out).
    CHECK_FALSE(fc::CopyActorFor(fc::kSpiritKind, true, {}));
    CHECK(fc::PackCopiesIn(R"({"forms": [{"actor": "CoopSpiritFairy"}]})") == std::set<std::string>{"CoopSpiritFairy"});
    CHECK_FALSE(fc::SpiritActorFor("Enemy_Stalchild"));
    CHECK(fc::LiftFor("CoopSpiritFairy") == doctest::Approx(1.0f));
    CHECK(fc::LiftFor("CoopFormCopy_Stalchild") == doctest::Approx(0.0f));
    // The fairy has no BSA: the copy is live without one, and the director places it (the watching game did not
    // take it as made and gave up, so their Link copy stayed shown).
    CHECK_FALSE(fc::HasBsa("CoopSpiritFairy"));
    CHECK(fc::HasBsa("CoopFormCopy_Stalchild"));
    // Heroes vs Villains shows a spirit with the Enemy forms switch off (the default) too.
    CHECK(fc::CopiesOn(false, true));
    CHECK(fc::CopiesOn(true, false));
    CHECK_FALSE(fc::CopiesOn(false, false));
}

TEST_CASE("hv spirit: a Villain carried by a Hero waits for the carry's end") {
    CHECK_FALSE(sp::SpiritOn(true, false, true, false));
    CHECK(sp::SpiritOn(true, false, false, false));  // let go: the spirit starts
}

TEST_CASE("hv spirit: a Villain holding a player waits until it lets go") {
    CHECK_FALSE(sp::SpiritOn(true, false, false, true));
    CHECK_FALSE(sp::SpiritOn(false, false, false, false));
    CHECK_FALSE(sp::SpiritOn(true, true, false, false));
}

TEST_CASE("hv leave: one press of the forms button leaves a possession at once, no hold") {
    // hv-night row 6: 6- and 15-frame taps never left (the half-second hold of the strip and the toggle).
    CoopEnemyForms::PossessLeave l;
    CHECK_FALSE(l.Step(false, true).leave);
    auto o = l.Step(true, true);
    CHECK(o.leave);
    CHECK(o.eat);
    o = l.Step(true, true);  // held on: once only, still ours
    CHECK_FALSE(o.leave);
    CHECK(o.eat);
    o = l.Step(true, false);  // the possession ended under it: the press stays ours until let go
    CHECK(o.eat);
    CHECK_FALSE(l.Step(false, false).eat);
    // A press begun before the possession is not one; a plain form's press is the strip's / toggle's as before.
    CHECK_FALSE(l.Step(true, false).eat);
    o = l.Step(true, true);
    CHECK_FALSE(o.leave);
    CHECK_FALSE(o.eat);
    l.Step(false, true);
    CHECK(l.Step(true, true).leave);
}
