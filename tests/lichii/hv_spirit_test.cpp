// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cmath>
#include <set>
#include <string>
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

TEST_CASE("hv spirit: starts beside a Hero, and not again when beside one") {
    // No Hero in our scene: the pick moves to the lowest number (another scene's place is not ours to compare).
    std::vector<CoopDbno::Teammate> heroes{Hero(3, 40.0f), Hero(2, 90.0f)};
    for (auto& t : heroes) t.scene = "Dungeon";
    sp::Spirit s;
    CHECK(s.Step(At(0, heroes)).hop_to == 2);
    CHECK(s.Step(At(16, heroes)).hop_to == 0);  // asked once
    auto in = At(100, heroes);
    in.moved = false;  // refused (the Hero is busy): again after a short wait
    CHECK(s.Step(in).hop_to == 0);
    CHECK(s.Step(At(100 + sp::kRetryMs, heroes)).hop_to == 2);
    // Thrown out of an enemy next to a Hero: nothing to move.
    const std::vector<CoopDbno::Teammate> near{Hero(2, 5.0f)};
    auto out_of = At(9000, near);
    out_of.thrown_out = true;
    CHECK(s.Step(out_of).hop_to == 0);
    CHECK(s.At() == 2);
    // Thrown out far from the Heroes of our scene: the nearest one of them.
    const std::vector<CoopDbno::Teammate> far{Hero(2, 90.0f), Hero(3, 40.0f)};
    out_of = At(20000, far);
    out_of.thrown_out = true;
    CHECK(s.Step(out_of).hop_to == 3);
}

// design-hv-villain-world-0143 V1 (Q3, row 941 "when switching between hero and villain enemies in the room respawn"):
// a side pick with a Hero in our scene moves nobody, near or far, downed or not; the move into another dungeon room
// was what loaded the room again.
TEST_CASE("hv spirit: a side pick with a Hero in the scene moves nobody") {
    std::vector<CoopDbno::Teammate> heroes{Hero(2, 90.0f), Hero(3, 40.0f)};
    heroes[1].state = CoopDbno::State::downed;
    sp::Spirit s;
    auto menu = At(0, heroes);
    menu.free = false;  // (the side row's menu still open)
    CHECK(s.Step(menu).hop_to == 0);
    CHECK(s.Step(At(100, heroes)).hop_to == 0);
    CHECK(s.At() == 3);  // (the nearest: the hop button goes on from it)
    CHECK(s.Step(At(5000, heroes)).hop_to == 0);  // nothing owed after
    // Hero again, then Villain again with the Heroes in another scene: today's move.
    auto hero = At(6000, heroes);
    hero.villain = false;
    s.Step(hero);
    for (auto& t : heroes) t.scene = "Dungeon";
    CHECK(s.Step(At(7000, heroes)).hop_to == 2);
    // A fall after a pick that moved nobody still goes back to a Hero.
    std::vector<CoopDbno::Teammate> here{Hero(2, 60.0f)};
    sp::Spirit f;
    auto in = At(0, here);
    in.life = 12;
    CHECK(f.Step(in).hop_to == 0);
    in = At(500, here);
    in.life = 8;
    CHECK(f.Step(in).hop_to == 2);
}

TEST_CASE("hv spirit: yields in an event or a menu, the pad whole but the forms button") {
    sp::Yield y;
    sp::YieldInput in;
    in.spirit = true;
    in.free = true;
    CHECK(y.Step(in) == sp::YieldWhy::none);
    in.free = false;  // a text box (a first rupee's), a shop, the pause menu
    CHECK(y.Step(in) == sp::YieldWhy::event_or_menu);
    in.free = true;
    CHECK(y.Step(in) == sp::YieldWhy::none);
    in.spirit = false;
    in.free = false;
    CHECK(y.Step(in) == sp::YieldWhy::none);  // (not a spirit: nothing of ours to yield)
    namespace g = CoopHvSpiritGame;
    namespace pad = CoopEnemyFormsGame::pad;
    const std::uint64_t all = pad::a | pad::b | pad::x | pad::y | pad::stick_l | pad::stick_l_dirs | pad::plus;
    CHECK(g::YieldPad(all, true, false) == (all & ~pad::stick_l));
    CHECK(g::YieldPad(all, false, false) == g::SpiritPad(all, false));
    CHECK(g::YieldPad(all, false, true) == g::SpiritPad(all, true));
    // design-form-buttons-0143: the forms button chosen (right stick) is the one a yielding spirit keeps from the game
    CHECK(g::YieldPad(all, true, false, pad::stick_r) == (all & ~pad::stick_r));
    CHECK(g::YieldPad(all, false, false, pad::stick_r) == g::SpiritPad(all, false, pad::stick_r));
}

TEST_CASE("hv spirit: A at a ladder or crawlspace yields for Link's own act, until he is on the ground again") {
    sp::Yield y;
    sp::YieldInput in;
    in.spirit = true;
    in.free = true;
    in.now_ms = 0;
    in.a_act = true;
    CHECK(y.Step(in) == sp::YieldWhy::act);
    in.a_act = false;
    in.now_ms = 100;
    in.movable = false;  // ClimbLadder, Climb, Crawl (234)
    for (int i = 0; i < 300; ++i, in.now_ms += 16) CHECK(y.Step(in) == sp::YieldWhy::act);  // a long ladder
    in.movable = true;  // off at the top
    for (int i = 1; i < sp::kActGroundFrames; ++i) CHECK(y.Step(in) == sp::YieldWhy::act);
    CHECK(y.Step(in) == sp::YieldWhy::none);  // flight again
    // A text box during the act: event first, the act still counted.
    in.a_act = true;
    in.movable = true;
    CHECK(y.Step(in) == sp::YieldWhy::act);
    in.a_act = false;
    in.movable = false;
    in.free = false;
    CHECK(y.Step(in) == sp::YieldWhy::event_or_menu);
    in.free = true;
    CHECK(y.Step(in) == sp::YieldWhy::act);
}

TEST_CASE("hv spirit: an act that never starts ends after a second, a void-out ends it at once") {
    sp::Yield y;
    sp::YieldInput in;
    in.spirit = true;
    in.free = true;
    in.now_ms = 1000;
    in.a_act = true;
    CHECK(y.Step(in) == sp::YieldWhy::act);
    in.a_act = false;
    in.now_ms = 1000 + sp::kActNeverMs - 1;
    CHECK(y.Step(in) == sp::YieldWhy::act);
    in.now_ms = 1000 + sp::kActNeverMs;
    CHECK(y.Step(in) == sp::YieldWhy::none);
    in.a_act = true;
    y.Step(in);
    in.a_act = false;
    in.movable = false;
    y.Step(in);
    in.void_out = true;
    CHECK(y.Step(in) == sp::YieldWhy::none);
    // The spirit ending mid-act (back to Hero, into an enemy): nothing left over.
    in.void_out = false;
    in.a_act = true;
    y.Step(in);
    in.a_act = false;
    in.spirit = false;
    y.Step(in);
    in.spirit = true;
    CHECK(y.Step(in) == sp::YieldWhy::none);
    CHECK_FALSE(y.InAct());
}

TEST_CASE("hv spirit: the side change line (L2) and the buttons line") {
    CHECK(sp::SideLine(true, std::nullopt, 2, 1, 7, 7) ==
          "hv side: now villain; moved no; difficulty count 2 -> 1; enemies live 7 / 7");
    sp::SideMove m;
    m.player = 2;
    m.distance_m = 41.25f;
    m.same_scene = false;
    CHECK(sp::SideLine(false, m, 1, 2, 7, 3) ==
          "hv side: now hero; moved beside player 2, 41.2 m, same scene n; difficulty count 1 -> 2; enemies live 7 / 3");
    CHECK(std::string(sp::kButtonsLine).find("X up") != std::string::npos);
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
    CHECK(early.refused == sp::HopRefused::wait);
    CHECK(sp::HopLine(early) == "Hop: wait 2 s");
    CHECK(sp::HopLine(press(2500)) == "Hop: wait 2 s");  // 1.5 s left, rounded up
    CHECK(press(4000).hop_to == 4);
    auto zero = At(4100, heroes);
    zero.button = true;
    zero.hop_wait_ms = 0;  // the host set no wait
    const sp::Output hop = s.Step(zero);
    CHECK(hop.hop_to == 2);
    CHECK(sp::HopLine(hop).empty());
}

// fix-hv-spirit-hop-silent-0152: a refused press said nothing.
TEST_CASE("hv spirit: a press with no Hero to go to says so") {
    std::vector<CoopDbno::Teammate> none;
    std::vector<CoopDbno::Teammate> downed{Hero(2, 30.0f)};
    downed[0].state = CoopDbno::State::downed;
    for (const auto* heroes : {&none, &downed}) {
        sp::Spirit s;
        CHECK(s.Step(At(0, *heroes)).refused == sp::HopRefused::none);  // the automatic move owed is not a press
        auto in = At(1000, *heroes);
        in.button = true;
        const sp::Output out = s.Step(in);
        CHECK(out.hop_to == 0);
        CHECK(out.refused == sp::HopRefused::no_hero);
        CHECK(sp::HopLine(out) == "Hop: no Hero to go to right now");
        in.now_ms = 1016;  // held on: one press, one line
        CHECK(s.Step(in).refused == sp::HopRefused::none);
        s.Step(At(1100, *heroes));
        in.now_ms = 1200;
        in.free = false;  // a trip under way
        CHECK(s.Step(in).refused == sp::HopRefused::none);
    }
    // The press that leaves an enemy is the possession's: no hop line, during its own wait neither.
    sp::Spirit f;
    auto in = At(1000, none);
    in.formed = true;
    in.button = true;
    in.hit_at_ms = 1000;
    CHECK(f.Step(in).refused == sp::HopRefused::none);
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

// fix-hv-stuck-form: the button was read only while the spirit was on, so the leaving press, still down, was a new one.
TEST_CASE("hv spirit: the press that leaves an enemy, still down when the spirit comes on, does not hop") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 30.0f)};
    sp::Spirit s;
    const auto step = [&](std::uint64_t now, bool held, bool formed) {
        auto in = At(now, heroes);
        in.formed = formed;
        in.button = sp::ButtonSeen(true, formed, sp::SpiritOn(true, formed, false, false), false, held);
        return s.Step(in);
    };
    step(0, false, true);
    step(100, true, true);
    CHECK(step(133, true, false).hop_to == 0);
    CHECK(step(200, false, false).hop_to == 0);
    CHECK(step(300, true, false).hop_to == 2);  // a press of its own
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

TEST_CASE("hv spirit: a Villain's hearts are held, in an enemy, over a loaded save, and given back as a Hero") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 4.0f)};
    sp::Spirit s;
    auto in = At(0, heroes);
    in.life = 0;  // (not up yet: no hearts to hold)
    CHECK_FALSE(s.Step(in).set_life);
    in.life = 12;
    CHECK_FALSE(s.Step(in).set_life);
    in = At(100, heroes);
    in.formed = true;
    in.life = 3;  // a hit, a fall or lava on the hidden Link
    CHECK(s.Step(in).set_life == 12);
    in.life = 20;  // hearts picked up are not his either
    CHECK(s.Step(in).set_life == 12);
    in.life = 12;
    CHECK_FALSE(s.Step(in).set_life);
    // A save made meanwhile and loaded again: no life while it loads, then the save's.
    in = At(200, heroes);
    in.life.reset();
    CHECK_FALSE(s.Step(in).set_life);
    in = At(5000, heroes);
    in.life = 8;
    CHECK(s.Step(in).set_life == 12);
    // A Hero again before that was written: once more, then his hearts are the game's.
    in = At(5100, heroes);
    in.villain = false;
    in.life = 8;
    CHECK(s.Step(in).set_life == 12);
    CHECK_FALSE(s.Step(in).set_life);
}

TEST_CASE("hv spirit: a Hero turned Villain while down is held at the hearts he is raised to, not at the down's life") {
    const std::vector<CoopDbno::Teammate> heroes{Hero(2, 4.0f)};
    sp::Spirit s;
    auto in = At(0, heroes);
    in.life = 1;  // downed
    in.life_owed = true;
    CHECK_FALSE(s.Step(in).set_life);
    in = At(16, heroes);  // up, the raise asked and not landed
    in.life = 1;
    in.life_owed = true;
    CHECK_FALSE(s.Step(in).set_life);
    in = At(32, heroes);
    in.life = 12;  // landed: these are his
    CHECK_FALSE(s.Step(in).set_life);
    in = At(48, heroes);
    in.life = 3;
    CHECK(s.Step(in).set_life == 12);
    in = At(64, heroes);  // the round's end, a Hero again
    in.villain = false;
    in.life = 3;
    CHECK(s.Step(in).set_life == 12);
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
    CHECK(s.Step(At(0, heroes)).hop_to == 0);  // (a side pick with a Hero in the scene: nobody moves)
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

TEST_CASE("heroes villains: the life a take hands to the form and the enemy gets back") {
    using CoopHvLife::HandOver;
    using CoopHvLife::Pair;
    // A Stalchild (2 of 2), bonus 100 %: twice its life; one hit is the bonus's, two are its own.
    const auto stalchild = HandOver::Of({2, 2}, 100, 100);
    REQUIRE(stalchild);
    CHECK(stalchild->Form() == Pair{4, 4});
    CHECK_FALSE(stalchild->Back(4, 2));  // nothing lost: nothing written
    CHECK_FALSE(stalchild->Back(2, 2));  // the bonus paid
    CHECK(stalchild->Back(1, 2) == 1);
    // Bonus 0 %: exactly its own life, a hurt one stays hurt.
    const auto hurt = HandOver::Of({5, 9}, 0, 100);
    REQUIRE(hurt);
    CHECK(hurt->Form() == Pair{5, 9});
    CHECK(hurt->Back(3, 5) == 3);
    CHECK_FALSE(hurt->Back(9, 5));  // never a heal over its life at the take
    CHECK_FALSE(hurt->Back(4, 3));  // nor over what it has now
    // The difficulty's longer life goes in and comes back out in the enemy's own units.
    const auto hard = HandOver::Of({4, 8}, 50, 150);
    REQUIRE(hard);
    CHECK(hard->Form() == Pair{12, 18});
    CHECK(hard->Back(3, 4) == 2);
    // The form never held it, or the enemy is dead by now: nothing written.
    CHECK_FALSE(hard->Back(std::nullopt, 4));
    CHECK_FALSE(hard->Back(1, 0));
    // No live enemy's words: no hand-over.
    CHECK_FALSE(HandOver::Of({0, 8}, 100, 100));
    CHECK_FALSE(HandOver::Of({3, 0}, 100, 100));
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
    CHECK(g::AsksOf(pad::y).raise);  // Y: the Malice raise, never the game's (SpiritPad above)
    CHECK_FALSE(asks.raise);
    // design-form-buttons-0143: with the right stick as the forms button its press is the hop, never the camera's;
    // the left stick press is then the game's nothing (not passed, not a hop).
    CHECK(g::SpiritPad(all, false, pad::stick_r) == (passed & ~pad::stick_r));
    CHECK(g::AsksOf(pad::stick_r, pad::stick_r).hop);
    CHECK_FALSE(g::AsksOf(pad::stick_l, pad::stick_r).hop);
    CHECK_FALSE(g::AsksOf(pad::stick_r).hop);  // (the default, the left stick: R3 is no hop)
    CHECK(g::SpiritPad(all, false, pad::stick_l) == passed);
}

TEST_CASE("hv spirit glue: doors from the walk's names and the actor's facing") {
    namespace g = CoopHvSpiritGame;
    CHECK(g::DoorCandidate("Obj_DoorShutter"));
    CHECK(g::DoorCandidate("Obj_SwitchShutter_A"));
    CHECK_FALSE(g::DoorCandidate("Enemy_Stalchild"));
    CHECK_FALSE(g::DoorCandidate("Obj_Do"));
    CHECK_FALSE(g::DoorCandidate("Obj_FireTemple_SwitchShutter_A_01"));  // (as before: only the boss doors' actors)
    const std::array<float, 9> facing_x{0, 0, 2, 0, 1, 0, 0, 0, 0};
    const auto d = g::DoorOf({1, 2, 3}, facing_x);
    REQUIRE(d);
    CHECK(d->face_x == doctest::Approx(1.0f));
    CHECK(d->face_z == doctest::Approx(0.0f));
    CHECK(d->foot[1] == doctest::Approx(2.0f));
    CHECK_FALSE(g::DoorOf({0, 0, 0}, std::array<float, 9>{}));
}

namespace {

coop::protocol::Message BossRoomSaid(std::uint8_t player, const CoopBoss::Room& room, coop::protocol::BossState state) {
    coop::protocol::BossRoom m;
    m.player_number = player;
    m.scene = std::string(room.scene);
    m.room = room.index;
    m.state = state;
    return m;
}

}  // namespace

TEST_CASE("hv spirit glue: every boss door is found by its place, with the room behind it") {
    namespace g = CoopHvSpiritGame;
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        CAPTURE(room.scene);
        CHECK(g::DoorCandidate(CoopBossDoor::ActorName(room.index)));
        const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room.index);
        REQUIRE(door != nullptr);
        CHECK(g::BossRoomBehind(room.scene, {door->x, door->y, door->z}) == &room);
        CHECK(g::BossRoomBehind(room.scene, {door->x, door->y + 3.0f, door->z}) == &room);  // on its way up
        CHECK(g::BossRoomBehind(room.scene, {door->x + 5.0f, door->y, door->z}) == nullptr);  // another shutter
        CHECK(g::BossRoomBehind("Field", {door->x, door->y, door->z}) == nullptr);
        // Out of the room before the door, in it past the door: the way in is held, the way out never.
        const float toward = (room.centre_x - door->x) * door->forward_x + (room.centre_z - door->z) * door->forward_z;
        REQUIRE(std::abs(toward) > 2.0f);
        const float way = toward > 0.0f ? 1.0f : -1.0f;
        const auto at = [&](float depth) {
            return CoopDbno::Vec3{door->x + way * depth * door->forward_x, door->y + 1.0f,
                                  door->z + way * depth * door->forward_z};
        };
        CHECK_FALSE(g::RoomSide(room, at(-0.5f)));
        CHECK_FALSE(g::InBossRoom(room, at(-0.5f)));
        CHECK(g::RoomSide(room, at(sp::kDoorOutM)));
        CHECK(g::InBossRoom(room, {room.centre_x, (room.y_low + room.y_high) / 2.0f, room.centre_z}));
        CHECK(g::HeroInBossRoom(room, {room.centre_x, (room.y_low + room.y_high) / 2.0f, room.centre_z}));
        CHECK_FALSE(g::HeroInBossRoom(room, at(-0.5f)));  // before the door: not in, though StillInside has slack
        // The far corner, just outside the circle (Morpha's square room): a Hero there is still in.
        const CoopDbno::Vec3 corner{room.centre_x + way * door->forward_x * (room.radius + 5.0f), room.y_low,
                                    room.centre_z + way * door->forward_z * (room.radius + 5.0f)};
        CHECK_FALSE(g::InBossRoom(room, corner));
        CHECK(g::HeroInBossRoom(room, corner));
        using Hold = g::BossDoorHold;
        CHECK(g::HoldAtBossDoor(room, at(-0.5f), false, true) == Hold::no_hero);
        CHECK(g::HoldAtBossDoor(room, at(-0.5f), true, true) == Hold::open);
        CHECK(g::HoldAtBossDoor(room, at(0.5f), false, std::nullopt) == Hold::open);
        // Only Jabu-Jabu's door makes its boss itself.
        CHECK(g::HoldAtBossDoor(room, at(-0.5f), true, std::nullopt) ==
              (room.index == 2 ? Hold::boss_not_made : Hold::open));
    }
}

TEST_CASE("hv spirit glue: a Hero is past the boss door from his intro until he leaves, wins or goes quiet") {
    using State = coop::protocol::BossState;
    const CoopBoss::Room& gohma = *CoopBoss::RoomByIndex(0);
    const CoopBoss::Room& dodongo = *CoopBoss::RoomByIndex(1);
    const auto is_hero = [](std::uint8_t n) { return n != 1 && n != 3; };  // 1 is us, 3 a Villain
    CoopBoss::Sync s;
    const auto say = [&](std::uint8_t player, State state, std::uint64_t now) {
        s.Receive(BossRoomSaid(player, gohma, state));
        const CoopBoss::Actions out = s.Tick(CoopBoss::Local{}, now);
        CHECK(out.send.empty());  // it only listens
        CHECK_FALSE(out.pull);
    };
    CHECK_FALSE(s.AnyIn(gohma, 0, is_hero));
    say(3, State::intro_end, 1'000'000);  // a Villain in there opens nothing
    CHECK_FALSE(s.HeroPastDoor(gohma, 1'000'000, is_hero));
    CHECK_FALSE(s.AnyIn(gohma, 1'000'000, is_hero));
    say(2, State::in_room, 2'000'000);  // near the door only
    CHECK(s.AnyIn(gohma, 2'000'000, is_hero));
    CHECK_FALSE(s.HeroPastDoor(gohma, 2'000'000, is_hero));
    say(2, State::intro_start, 3'000'000);
    CHECK(s.HeroPastDoor(gohma, 3'000'000, is_hero));
    CHECK(s.HeroPastDoor(gohma, 1'000'000, is_hero));  // the server's time stepped back
    CHECK_FALSE(s.HeroPastDoor(dodongo, 3'000'000, is_hero));
    CHECK_FALSE(s.HeroPastDoor(gohma, 3'000'001 + CoopBoss::Sync::kFightQuietUs, is_hero));  // not heard since
    CHECK_FALSE(s.AnyIn(gohma, 3'000'001 + CoopBoss::Sync::kFightQuietUs, is_hero));
    say(2, State::left, 4'000'000);
    CHECK_FALSE(s.HeroPastDoor(gohma, 4'000'000, is_hero));
    say(2, State::intro_end, 5'000'000);
    CHECK(s.HeroPastDoor(gohma, 5'000'000, is_hero));
    say(2, State::defeated, 6'000'000);
    CHECK_FALSE(s.HeroPastDoor(gohma, 6'000'000, is_hero));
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

// fix-hv-reshow: /side villain, hero, villain, hero with Enemy forms off. Our fairy's PLAYER_FORM is said off when
// each spirit ends, so the other game stops hiding our Link both times (before: the second hero stayed hidden).
TEST_CASE("hv spirit: villain, hero, villain, hero: the other game shows our Link again each time") {
    namespace fc = CoopFormCopies;
    fc::Sender sender;     // our game (B)
    fc::Copies copies;     // the other game (A)
    fc::Sender::Ours ours;  // CoopFormCopiesGame::SetOurs's state: only the spirit sets it (Enemy forms off)
    const std::string scene = "FireTemple";
    const std::set<std::string> pack{std::string(fc::kSpiritActor)};
    std::uint64_t now = 1000;
    std::uint32_t spells = 0;
    std::uint32_t epoch = 0;
    bool was_active = false;
    auto frame = [&](bool villain) {
        const bool active = sp::SpiritOn(villain, false, false, false);
        if (active && !was_active) epoch = 0x40000000u + ++spells;
        switch (sp::FairyOursStep(active, was_active, false)) {
            case sp::FairyOurs::on: ours = {true, epoch, std::string(fc::kSpiritKind), scene}; break;
            case sp::FairyOurs::off: ours = {false, 0, {}, scene}; break;
            case sp::FairyOurs::leave: break;
        }
        was_active = active;
        auto out = sender.Tick(ours, false, now);
        if (out.form) {
            out.form->player_number = 2;
            copies.Form(*out.form, now);
        }
        for (const auto& w : copies.Plan(scene, pack, now, nullptr, {})) copies.Live(w.player, w.epoch, true, now);
        now += 100;
        return copies.HideLinkOf().contains(2);
    };
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        frame(true);
        CHECK(frame(true));    // a Villain: their Link hidden behind the fairy
        frame(false);
        // a Hero again: shown once the off's bridge (kBridgeOffMs, PR 389 R4: a next form may follow) has run out
        for (std::uint64_t waited = 0; waited < fc::Copies::kBridgeOffMs; waited += 100) frame(false);
        CHECK_FALSE(frame(false));
    }
}

TEST_CASE("hv spirit: a frame with no place keeps our fairy, only leaving the spirit clears it") {
    CHECK(sp::FairyStepOf(true, true, false) == sp::FairyStep::show);
    CHECK(sp::FairyStepOf(true, true, true) == sp::FairyStep::show);
    CHECK(sp::FairyStepOf(true, false, true) == sp::FairyStep::keep);  // a load: was "no longer a spirit" each frame
    CHECK(sp::FairyStepOf(false, true, true) == sp::FairyStep::clear);
    CHECK(sp::FairyStepOf(false, false, false) == sp::FairyStep::keep);
}

// fix-hv-barrier2 (lane NEXT2-114): pushed north into the z -85 wall, the spirit slid along it from x -3 to 4 and no
// "stuck at" line came: the old test asked for a place still within 0.1 m.
TEST_CASE("hv spirit: pushed into a wall and sliding along it is said stuck once") {
    namespace sp = CoopHvSpirit;
    sp::Stuck stuck;
    const CoopDbno::Vec3 north{0.0f, 0.0f, sp::kFlyMps};
    int said = 0;
    for (std::uint64_t t = 0; t <= 6000; t += 16) {
        const float x = -3.0f + 7.0f * static_cast<float>(t) / 6000.0f;  // along the wall, never into it
        if (stuck.Step(1000 + t, CoopDbno::Vec3{x, 114.8f, -85.5f}, north)) ++said;
    }
    CHECK(said == 1);

    // Free flight makes its way: never said.
    sp::Stuck free;
    bool any = false;
    for (std::uint64_t t = 0; t <= 6000; t += 16) {
        const float z = -100.0f + sp::kFlyMps * static_cast<float>(t) / 1000.0f;
        any = any || free.Step(1000 + t, CoopDbno::Vec3{-7.0f, 118.0f, z}, north).has_value();
    }
    CHECK_FALSE(any);

    // X held under a ceiling: the height is the way asked.
    sp::Stuck up;
    any = false;
    for (std::uint64_t t = 0; t <= 2000; t += 16) {
        any = any || up.Step(1000 + t, CoopDbno::Vec3{0.0f, 120.0f, 0.0f}, CoopDbno::Vec3{0.0f, sp::kRiseMps, 0.0f})
                         .has_value();
    }
    CHECK(any);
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
