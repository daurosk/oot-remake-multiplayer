// Tests for down but not out (lichii/hook/coop_dbno.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/scene_place.hpp"
#include "coop_dbno.h"
#include "coop_rogue_run.h"

namespace proto = coop::protocol;
using CoopDbno::Event;
using CoopDbno::Guard;
using CoopDbno::Guarded;
using CoopDbno::Input;
using CoopDbno::Machine;
using CoopDbno::Output;
using CoopDbno::Rules;
using CoopDbno::State;
using CoopDbno::Teammate;
using CoopDbno::Vec3;

namespace {

constexpr std::uint64_t kS = 1'000'000;
constexpr std::uint64_t kFrame = 50'000;  // 20 frames a second

Rules On() {
    Rules r;
    r.on = true;
    return r;
}

Teammate Mate(std::uint8_t number, const Vec3& at = {1, 0, 0}, State state = State::up,
              std::string scene = "spot00") {
    Teammate t;
    t.number = number;
    t.state = state;
    t.in_game = true;
    t.scene = std::move(scene);
    t.position = at;
    return t;
}

// One player's game: the machine, its clock and what the frame is given.
struct Game {
    Machine machine;
    std::uint64_t now = 10 * kS;
    Rules rules = On();
    bool connected = true;
    bool on_title = false;
    bool session_over = false;    // left, kicked, the host gone: no session comes back by itself
    bool guard_live = true;
    std::optional<std::int32_t> life = 12;
    std::optional<std::int32_t> max_life = 40;
    std::optional<std::string> scene = "spot00";
    Vec3 position{0, 0, 0};
    std::vector<Teammate> team{Mate(1)};
    std::vector<proto::DbnoStatus> sent;
    std::vector<Event> events;
    // The respawn's move: how it goes (answered the frame after it is asked).
    CoopDbno::Moved beside_result = CoopDbno::Moved::done;
    CoopDbno::Moved entrance_result = CoopDbno::Moved::done;
    CoopDbno::Moved pending = CoopDbno::Moved::none;
    int beside_asks = 0;
    int entrance_asks = 0;
    bool enemy_near_us = false;
    bool bottled_fairy = false;
    bool give_up = false;  // row 330: A held (downed)
    bool game_over = false;       // row 350: the game's Game Over saved (one frame: Step clears it)
    bool villain = false;         // Heroes vs Villains
    bool boss_fight = false;      // design-dbno-boss-revive-grow-0142: CoopBoss::Fighting
    bool boss_spectate = false;   // design-boss-owner-model-0144 P5: the fight with boss_down_spectate on
    Input::Run run{};             // design-rogue-core P1c: a Trial of Courage run (wave_start: one frame)
    bool world_held = false;      // fix-trial-bleed-out-in-pick-0153: the party's pick holds every world
    // Teammate::here as the glue's ShownHere gives it outside a dungeon (in
    // the game, our place, a position); false: the test sets it itself.
    bool auto_here = true;

    Output Step(bool lethal = false) {
        now += kFrame;
        if (auto_here) {
            for (Teammate& t : team) {
                t.here = t.in_game && t.scene && scene && proto::same_place(*t.scene, *scene) && t.position &&
                         std::isfinite((*t.position)[0]) && std::isfinite((*t.position)[1]) &&
                         std::isfinite((*t.position)[2]);
            }
        }
        Input in;
        in.now_us = now;
        in.rules = rules;
        in.connected = connected;
        in.session_over = session_over;
        in.on_title = on_title;
        in.guard_live = guard_live;
        in.lethal = lethal;
        in.life = life;
        in.max_life = max_life;
        in.scene = scene;
        in.position = position;
        in.team = team;
        in.moved = std::exchange(pending, CoopDbno::Moved::none);
        in.enemy_near_us = enemy_near_us;
        in.bottled_fairy = bottled_fairy;
        in.give_up = give_up;
        in.game_over = std::exchange(game_over, false);
        in.villain = villain;
        in.boss_fight = boss_fight;
        in.boss_spectate = boss_spectate;
        in.run = run;
        in.world_held = world_held;
        run.wave_start = false;
        Output out = machine.Frame(in);
        if (out.move_beside != 0) {
            ++beside_asks;
            pending = beside_result;
        }
        if (out.move_entrance) {
            ++entrance_asks;
            pending = entrance_result;
        }
        if (out.write_life) {
            life = *out.write_life;
        }
        if (out.send) {
            sent.push_back(*out.send);
        }
        events.insert(events.end(), out.events.begin(), out.events.end());
        return out;
    }
    // A lethal hit as the guard leaves it: a quarter heart, and the flag.
    Output Down() {
        life = CoopDbno::kDownedLife;
        return Step(true);
    }
    Output Run(std::uint64_t us) {
        Output out;
        for (const std::uint64_t until = now + us; now < until;) {
            out = Step();
        }
        return out;
    }
    // The same with player `from` holding the revive button all along.
    Output RunHeld(std::uint64_t us, std::uint8_t from = 1) {
        Output out;
        for (const std::uint64_t until = now + us; now < until;) {
            machine.Hold(from, true, now);
            out = Step();
        }
        return out;
    }
    bool Saw(Event e) const { return std::find(events.begin(), events.end(), e) != events.end(); }
};

}  // namespace

TEST_CASE("dbno guard: a hit that would kill leaves a quarter heart, one that would not is the game's") {
    CHECK(Guarded(Guard::last_stand, 12, 4).sum == 4);
    CHECK_FALSE(Guarded(Guard::last_stand, 12, 4).lethal);
    CHECK(Guarded(Guard::last_stand, 12, 11).sum == 11);
    CHECK_FALSE(Guarded(Guard::last_stand, 12, 11).lethal);
    // Exactly the last life, and more than it.
    CHECK(Guarded(Guard::last_stand, 12, 12).sum == 11);
    CHECK(Guarded(Guard::last_stand, 12, 12).lethal);
    CHECK(Guarded(Guard::last_stand, 12, 80).sum == 11);
    CHECK(Guarded(Guard::last_stand, 12, 80).lethal);
    // Already on the last quarter: nothing more to take, and down.
    CHECK(Guarded(Guard::last_stand, 1, 1).sum == 0);
    CHECK(Guarded(Guard::last_stand, 1, 1).lethal);
    // Healing and nothing are never touched.
    CHECK(Guarded(Guard::last_stand, 4, -8).sum == -8);
    CHECK_FALSE(Guarded(Guard::last_stand, 4, -8).lethal);
    CHECK(Guarded(Guard::last_stand, 4, 0).sum == 0);
    // A Link the game already has at no life is the game's.
    CHECK(Guarded(Guard::last_stand, 0, 4).sum == 4);
    CHECK_FALSE(Guarded(Guard::last_stand, 0, 4).lethal);
}

TEST_CASE("dbno guard: off is the game's own, shielded takes nothing") {
    CHECK(Guarded(Guard::off, 4, 80).sum == 80);
    CHECK_FALSE(Guarded(Guard::off, 4, 80).lethal);
    CHECK(Guarded(Guard::shielded, 1, 80).sum == 0);
    CHECK_FALSE(Guarded(Guard::shielded, 1, 80).lethal);
    CHECK(Guarded(Guard::shielded, 1, -8).sum == 0);  // a downed Link does not heal himself up
}

TEST_CASE("dbno guard: the Life step's lethal hit shields at once and is counted once") {
    CoopDbno::LifeGuard guard;
    CHECK_FALSE(guard.Live());
    CHECK(guard.Step(4, 80) == 80);  // off until the frame says otherwise
    CHECK_FALSE(guard.TakeLethal());

    guard.Set(Guard::last_stand);
    CHECK(guard.Step(12, 4) == 4);
    CHECK_FALSE(guard.TakeLethal());
    CHECK(guard.Step(8, 8) == 7);
    CHECK(guard.Get() == Guard::shielded);
    CHECK(guard.Step(1, 8) == 0);  // a second hit in the same frame
    CHECK(guard.TakeLethal());
    CHECK_FALSE(guard.TakeLethal());
}

// Player report 34 (Kerbex's 0.11.0 log): a PvP hit of 2 at life 2 went in as
// the game's own hit, which the guard held at 1 (downed); 400 ms later PvP's
// fallback wrote the life it expected, 0, and the downed Link died.
TEST_CASE("dbno guard: a write past the Life step is guarded as the step is") {
    CoopDbno::LifeGuard guard;
    guard.Set(CoopDbno::Guard::last_stand);
    // The game's own hit: held back, downed.
    CHECK(guard.Step(2, 2) == 1);
    CHECK(guard.Get() == CoopDbno::Guard::shielded);
    // The fallback write of what PvP expected: nothing more is taken.
    CHECK(CoopDbno::GuardedWrite(guard, 1, 0) == 1);
    CHECK(guard.TakeLethal());
    CHECK_FALSE(guard.TakeLethal());  // counted once
    // Without the game's hit (it never came): the write itself downs him.
    guard.Set(CoopDbno::Guard::last_stand);
    CHECK(CoopDbno::GuardedWrite(guard, 2, 0) == CoopDbno::kDownedLife);
    CHECK(guard.TakeLethal());
    // A write that does not kill, and the rules off: as asked.
    guard.Set(CoopDbno::Guard::last_stand);
    CHECK(CoopDbno::GuardedWrite(guard, 8, 6) == 6);
    guard.Set(CoopDbno::Guard::off);
    CHECK(CoopDbno::GuardedWrite(guard, 2, 0) == 0);
    CHECK(CoopDbno::GuardedWrite(guard, 2, 5) == 5);  // a raise is never held
}

TEST_CASE("dbno guard: the game's thread and the frame's may run at once") {
    CoopDbno::LifeGuard guard;
    guard.Set(Guard::last_stand);
    std::int32_t life = 1000;
    int lethal_seen = 0;
    std::thread game([&] {
        for (int i = 0; i < 20000 && life > 0; ++i) {
            life -= guard.Step(life, 7);
        }
    });
    for (int i = 0; i < 20000; ++i) {
        lethal_seen += guard.TakeLethal() ? 1 : 0;
    }
    game.join();
    lethal_seen += guard.TakeLethal() ? 1 : 0;
    CHECK(life == CoopDbno::kDownedLife);  // never 0, whatever the timing
    CHECK(lethal_seen == 1);
}

TEST_CASE("dbno: up with a teammate up the guard is the last stand, alone, off or unhooked it is off") {
    Game g;
    CHECK(g.Step().guard == Guard::last_stand);
    CHECK(g.Step().state == State::up);
    CHECK(g.sent.empty());  // up is no news

    g.team.clear();
    CHECK(g.Step().guard == Guard::off);
    g.team = {Mate(1, {1, 0, 0}, State::downed)};
    CHECK(g.Step().guard == Guard::off);  // nobody could revive us
    g.team = {Mate(1)};
    g.team[0].in_game = false;  // on the title screen
    CHECK(g.Step().guard == Guard::off);
    g.team = {Mate(1, {900, 0, 0}, State::up, "spot01")};
    CHECK(g.Step().guard == Guard::last_stand);  // far away still counts: they can come

    g.rules.on = false;
    CHECK(g.Step().guard == Guard::off);
    g.rules.on = true;
    g.connected = false;
    CHECK(g.Step().guard == Guard::off);
    g.connected = true;
    g.guard_live = false;
    CHECK(g.Step().guard == Guard::off);
    // And a lethal flag from nowhere downs nobody then.
    CHECK(g.Step(true).state == State::up);
}

TEST_CASE("dbno: a bottled fairy is the game's own revive: no last stand, its death runs, back up, never downed (row 162)") {
    Game g;
    CHECK(g.Step().guard == Guard::last_stand);
    g.bottled_fairy = true;
    CHECK(g.Step().guard == Guard::off);  // the lethal hit is the game's: its death, its fairy
    // The game's death at no life, then its fairy brings him back within the dying watch.
    g.life = 0;
    g.Run(3 * kS);
    CHECK(g.machine.Now() == State::up);
    g.bottled_fairy = false;  // the fairy left the bottle
    g.life = 32;
    const Output back = g.Step();
    CHECK(back.state == State::up);
    CHECK(back.guard == Guard::last_stand);  // the next lethal hit downs him again
    CHECK(g.events.empty());
    CHECK(g.sent.empty());  // nobody was told he was down
    // A fairy that does not save him (the life stays 0): out, as the game's own death.
    g.bottled_fairy = true;
    g.Step();
    g.life = 0;
    g.Run(CoopDbno::kDyingUs + kS);
    CHECK(g.machine.Now() == State::out);
    CHECK(g.Saw(Event::died));
    // Already down, a fairy changes nothing: still shielded, the teammates' revive.
    Game d;
    d.Step();
    d.Down();
    d.bottled_fairy = true;
    CHECK(d.Step().guard == Guard::shielded);
    CHECK(d.machine.Now() == State::downed);
}

TEST_CASE("dbno: a lethal hit downs, tells everyone, shields, and the bleed-out runs") {
    Game g;
    g.Step();
    const Output o = g.Down();
    CHECK(o.state == State::downed);
    CHECK(o.guard == Guard::shielded);
    CHECK(g.Saw(Event::went_down));
    REQUIRE(g.sent.size() == 1);
    CHECK(g.sent[0] == proto::DbnoStatus{0, State::downed, 450, 0, 0, 50});
    CHECK(o.left_us == 45 * kS);
    CHECK(o.reviver == 0);

    const Output later = g.Run(10 * kS);
    CHECK(later.state == State::downed);
    CHECK(later.left_us == doctest::Approx(35.0 * kS).epsilon(0.01));
    // Told again twice a second, not every frame.
    CHECK(g.sent.size() >= 19);
    CHECK(g.sent.size() <= 22);
    CHECK(g.sent.back().left_tenths == doctest::Approx(350).epsilon(0.02));
    CHECK(g.life == CoopDbno::kDownedLife);
}

TEST_CASE("dbno: the downed life is put back when the game changes it") {
    Game g;
    g.Down();
    g.life = 8;  // a heart rolled into him
    CHECK(g.Step().write_life == CoopDbno::kDownedLife);
    CHECK_FALSE(g.Step().write_life);
}

TEST_CASE("dbno: bled out spectates the one still up, shielded, life kept, and says so") {
    Game g;
    g.rules.bleed_s = 10;
    g.team = {Mate(3, {20, 0, 0})};
    g.Down();
    const Output o = g.Run(10 * kS + kFrame);
    CHECK(o.state == State::spectating);
    CHECK(o.guard == Guard::shielded);
    CHECK(o.watching == 3);
    CHECK(g.Saw(Event::bled_out));
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK(g.life == CoopDbno::kDownedLife);
    CHECK(g.sent.back() == proto::DbnoStatus{0, State::spectating, 0, 0, 0});
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{g.sent.back()}, bytes) == proto::Error::none);
    // A hit while spectating takes nothing; a heart rolled in is put back.
    g.life = 8;
    CHECK(g.Step().write_life == CoopDbno::kDownedLife);
}

TEST_CASE("dbno: the game over when nobody is left: out, the life goes, the game's death, then a continue") {
    Game g;
    g.Down();
    g.team = {Mate(1, {1, 0, 0}, State::spectating)};
    const Output o = g.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK(o.state == State::out);
    CHECK(o.guard == Guard::off);
    CHECK(g.Saw(Event::wiped));
    CHECK(g.life == 0);
    CHECK(g.sent.back() == proto::DbnoStatus{0, State::out, 0, 0, 0});

    // Dead on the ground, the game over screen (no Link), then a continue.
    g.Run(2 * kS);
    g.life.reset();
    g.Run(3 * kS);
    CHECK(g.machine.Now() == State::out);
    g.life = 12;
    CHECK(g.Step().state == State::up);
    CHECK(g.Saw(Event::back));
    CHECK(g.sent.back() == proto::DbnoStatus{});
    // The teammate was spectating, so it went out with us (its own Game Over). Until it is back up,
    // nobody else is up: the game's own rules (no last stand alone).
    g.team[0].state = State::out;
    CHECK(g.Step().guard == Guard::off);
    // Its continue: up again, and the last stand is back for both.
    g.team[0].state = State::up;
    CHECK(g.Step().guard == Guard::last_stand);
}

TEST_CASE("dbno: out and the write did not hold: written again, a fairy brings him back") {
    Game g;
    g.Down();
    g.team = {Mate(1, {1, 0, 0}, State::out)};
    g.Run(CoopDbno::kWipeGraceUs);  // nobody up: out, life written 0
    REQUIRE(g.machine.Now() == State::out);
    g.life = 1;  // the game put it back before it looked
    int writes = 0;
    for (int i = 0; i < 20; ++i) {  // one second
        const Output o = g.Step();
        if (o.write_life) {
            CHECK(*o.write_life == 0);
            ++writes;
            g.life = 1;
        }
    }
    CHECK(writes == 2);
    CHECK(g.machine.Now() == State::out);
    g.life = 0;
    g.Step();
    g.life = 20;  // the fairy
    CHECK(g.Step().state == State::up);
}

TEST_CASE("dbno: a held revive fills the ring, stops the bleed-out, and brings him up with the rules' hearts") {
    Game g;
    g.Down();
    g.Run(5 * kS);
    const std::uint64_t left = g.Step().left_us;
    g.sent.clear();

    Output o = g.RunHeld(2500'000);
    CHECK(o.state == State::downed);
    CHECK(o.reviver == 1);
    CHECK(o.progress == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(o.left_us == left);  // stands still
    // The ring is told ten times a second, with the reviver.
    CHECK(g.sent.size() >= 24);
    CHECK(g.sent.size() <= 26);
    CHECK(g.sent.front().reviver == 1);
    CHECK(g.sent.back().progress == doctest::Approx(127).epsilon(0.1));

    o = g.RunHeld(2500'000 + kFrame);
    CHECK(o.state == State::up);
    CHECK(g.Saw(Event::revived));
    CHECK(g.life == 12);
    CHECK(g.sent.back() == proto::DbnoStatus{});
    // Shielded for a moment, then the last stand again.
    CHECK(o.guard == Guard::shielded);
    CHECK(g.Run(kS).guard == Guard::shielded);
    CHECK(g.Run(kS + kFrame).guard == Guard::last_stand);
}

TEST_CASE("dbno: the revive names who did it, and a Link with few hearts gets no more than he has") {
    Game g;
    g.team = {Mate(1, {50, 0, 0}), Mate(3)};
    g.max_life = 8;
    g.rules.revive_life = 40;
    g.Down();
    Output o;
    for (int i = 0; i < 120 && g.machine.Now() == State::downed; ++i) {
        g.machine.Hold(3, true, g.now);
        o = g.Step();
    }
    CHECK(g.machine.Now() == State::up);
    CHECK(o.by == 3);
    CHECK(g.life == 8);
}

TEST_CASE("dbno: letting go empties the ring and the bleed-out goes on") {
    Game g;
    g.Down();
    Output o = g.RunHeld(4 * kS);
    CHECK(o.progress > 0.6f);
    const std::uint64_t left = o.left_us;
    g.machine.Hold(1, false, g.now);
    o = g.Step();
    CHECK(o.reviver == 0);
    CHECK(o.progress == 0.0f);
    CHECK(g.sent.back().reviver == 0);
    CHECK(g.sent.back().progress == 0);
    o = g.Run(kS);
    CHECK(o.left_us < left);
    // Starting over starts from nothing.
    o = g.RunHeld(kS);
    CHECK(o.progress == doctest::Approx(1.0f / 5.0f).epsilon(0.1));
}

TEST_CASE("dbno: the downed line's share is the one told the reviver, never a new one each frame (row 404)") {
    // rc7: the downed player's banner line ('Saria is reviving you  0:45  NN%') took Output::progress, a new share
    // nearly every frame, and blinked; the reviver's line ('Reviving P2  NN%') takes the share from DBNO_STATE, at most
    // ten a second, and stayed steady on the same banner code. One writer of the share for both lines: what is told.
    const auto share = [](float p) { return static_cast<int>(p * 100.0f); };
    Game g;
    CHECK_FALSE(g.machine.ToldProgress());  // nothing told yet
    g.Down();
    REQUIRE(g.machine.ToldProgress());
    CHECK(*g.machine.ToldProgress() == 0.0f);
    g.sent.clear();
    int frames = 0, changes = 0, raw_changes = 0, last = 0, last_raw = 0;
    Output o;
    while (g.machine.Now() == State::downed && frames < 400) {
        const std::size_t sends = g.sent.size();
        g.machine.Hold(1, true, g.now);
        o = g.Step();
        ++frames;
        const auto told = g.machine.ToldProgress();
        REQUIRE(told);
        if (g.machine.Now() != State::downed) break;
        // Always the value last sent: the reviver's line shows the same share at the same moment.
        REQUIRE_FALSE(g.sent.empty());
        CHECK(*told == doctest::Approx(static_cast<float>(g.sent.back().progress) / 255.0f));
        if (share(*told) != last) {
            ++changes;
            CHECK(g.sent.size() == sends + 1);  // it changes only with a DBNO_STATE sent this frame
            last = share(*told);
        }
        if (share(o.progress) != last_raw) {
            ++raw_changes;
            last_raw = share(o.progress);
        }
    }
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::revived));
    // 5 s held at kStateSendRevivingUs (100 ms): about 50 changes, against a new share each frame before.
    const std::uint64_t held_us = static_cast<std::uint64_t>(frames) * kFrame;
    CHECK(changes <= static_cast<int>(held_us / CoopDbno::kStateSendRevivingUs) + 1);
    CHECK(raw_changes > changes);  // (the per-frame share the line used to show)
    // Cancelled: the reviver lets go and the told share is 0 at once (the reviver's change is told the same frame).
    Game c;
    c.Down();
    c.RunHeld(2 * kS);
    REQUIRE(*c.machine.ToldProgress() > 0.3f);
    c.machine.Hold(1, false, c.now);
    c.Step();
    CHECK(*c.machine.ToldProgress() == 0.0f);
    // Offline nothing is told: the glue falls back to the frame's own share (nobody can revive us then anyway).
    c.connected = false;
    c.Step();
    CHECK_FALSE(c.machine.ToldProgress());
}

TEST_CASE("dbno: a hold whose messages stop counts for a moment only") {
    Game g;
    g.Down();
    g.RunHeld(kS);
    CHECK(g.Run(CoopDbno::kHoldLiveUs - 2 * kFrame).reviver == 1);
    CHECK(g.Run(4 * kFrame).reviver == 0);
}

TEST_CASE("dbno: only a teammate who is up, here and beside him revives") {
    const auto held = [](Game& g, std::uint8_t from = 1) { return g.RunHeld(kS, from).reviver; };
    {
        Game g;
        g.team = {Mate(1, {4.0f, 0, 0})};  // too far (reach 2.5 m, a little slack)
        g.Down();
        CHECK(held(g) == 0);
        g.team = {Mate(1, {3.0f, 0, 0})};  // within the slack
        CHECK(held(g) == 1);
    }
    {
        Game g;
        g.team = {Mate(1, {1, 3.5f, 0})};  // on the ledge above
        g.Down();
        CHECK(held(g) == 0);
    }
    {
        Game g;
        g.Down();  // downed beside them (row 334), then they are in another scene
        g.team = {Mate(1, {1, 0, 0}, State::up, "spot01")};
        // (within kNearbyGraceUs: still downed, no revive from there; past it the entrance, rows 318 + 334)
        CHECK(g.RunHeld(CoopDbno::kNearbyGraceUs / 2, 1).reviver == 0);
        CHECK(g.machine.Now() == State::downed);
    }
    {
        Game g;
        g.team = {Mate(1), Mate(2, {1, 0, 0}, State::downed)};
        g.Down();
        CHECK(held(g, 2) == 0);  // the downed cannot revive
        CHECK(held(g, 9) == 0);  // nor someone who is not in the game
        CHECK(held(g, 0) == 0);
        CHECK(held(g, 200) == 0);
    }
    {
        Game g;
        g.team = {Mate(1)};
        g.Down();
        g.team[0].position.reset();  // no puppet to measure from
        CHECK(g.RunHeld(CoopDbno::kNearbyGraceUs / 2, 1).reviver == 0);
        CHECK(g.machine.Now() == State::downed);
        g.team = {Mate(1, {std::nanf(""), 0, 0})};
        CHECK(g.RunHeld(CoopDbno::kNearbyGraceUs / 4, 1).reviver == 0);
        CHECK(g.machine.Now() == State::downed);
    }
}

TEST_CASE("dbno: whoever revives us stays ours past the start reach, so the line and the ring never flash (row 389)") {
    // The reviver's puppet at the edge of the downed game's reach (2.5 m x kReviveSlack = 3.25 m), coming and going
    // a little each frame as both games see the other late: before, each frame past it dropped the reviver, emptied
    // the ring and the line went "You are down" for that frame.
    Game g;
    g.team = {Mate(1, {3.0f, 0, 0})};
    g.Down();
    Output o = g.RunHeld(kS);
    CHECK(o.reviver == 1);
    const float before = o.progress;
    int dropped = 0;
    for (int i = 0; i < 20 && g.machine.Now() == State::downed; ++i) {
        g.team[0].position = Vec3{i % 2 == 0 ? 3.5f : 3.1f, 0.3f, 0};
        g.machine.Hold(1, true, g.now);
        o = g.Step();
        dropped += o.reviver != 1 ? 1 : 0;
    }
    CHECK(dropped == 0);
    CHECK(o.progress > before);
    // A frame with no Link read (no life): nothing judged, the reviver and the ring stay.
    const float kept = o.progress;
    g.life.reset();
    g.machine.Hold(1, true, g.now);
    o = g.Step();
    CHECK(o.reviver == 1);
    CHECK(o.progress == doctest::Approx(kept));
    g.life = CoopDbno::kDownedLife;
    // Held on to the end: up, in the rules' five seconds of holding (no restart on the way).
    o = g.RunHeld(4 * kS + kFrame);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::revived));
    // Far past it (the reviver's own game lets go before this): dropped.
    Game h;
    h.team = {Mate(1, {3.0f, 0, 0})};
    h.Down();
    CHECK(h.RunHeld(kS).reviver == 1);
    h.team[0].position = Vec3{4.5f, 0, 0};
    CHECK(h.RunHeld(kFrame).reviver == 0);
    // Someone new is taken only within the start reach, never the keep reach.
    Game n;
    n.team = {Mate(1, {3.5f, 0, 0})};
    n.Down();
    CHECK(n.RunHeld(kS).reviver == 0);
}

TEST_CASE("dbno: a teammate beside him in the other era's scene of his place revives (row 221)") {
    Game g;
    g.scene = "Graveyard_Child";
    g.team = {Mate(1, {1, 0, 0}, State::up, "Graveyard_Adult")};
    g.Down();
    CHECK(g.RunHeld(kS, 1).reviver == 1);
    Game h;
    h.scene = "Graveyard_Child";
    h.team = {Mate(1, {1, 0, 0}, State::up, "Graveyard_Adult")};
    h.Down();
    h.team[0].scene = "Kakariko_Adult";  // then in another place (within kNearbyGraceUs: still downed)
    CHECK(h.RunHeld(CoopDbno::kNearbyGraceUs / 2, 1).reviver == 0);
    CHECK(h.machine.Now() == State::downed);
}

TEST_CASE("dbno: two revivers: whoever began goes on, then the lower number") {
    Game g;
    g.team = {Mate(1), Mate(3)};
    g.Down();
    g.machine.Hold(3, true, g.now);
    CHECK(g.Step().reviver == 3);
    g.machine.Hold(1, true, g.now);
    g.machine.Hold(3, true, g.now);
    CHECK(g.Step().reviver == 3);
    g.machine.Hold(3, false, g.now);
    const Output o = g.Step();
    CHECK(o.reviver == 1);
    CHECK(o.progress > 0.0f);  // the ring is the downed player's: it goes on
}

TEST_CASE("dbno: nobody left standing for three seconds is out, a moment of it is not") {
    Game g;
    g.Down();
    g.team[0].state = State::downed;
    CHECK(g.Run(2 * kS).state == State::downed);
    g.team[0].state = State::up;
    g.Step();
    g.team[0].state = State::downed;
    CHECK(g.Run(2 * kS).state == State::downed);  // counted from the start again
    CHECK(g.Run(kS + 2 * kFrame).state == State::out);
    CHECK(g.Saw(Event::wiped));
    CHECK(g.life == 0);
}

TEST_CASE("dbno: the connection drops while down: still down, nothing sent, no wipe, the bleed-out runs on") {
    Game g;
    g.Down();
    g.sent.clear();
    g.connected = false;
    CHECK(g.Run(2 * kS).state == State::downed);
    CHECK(g.sent.empty());
    // Back in time: still down, and the new connection is told.
    g.connected = true;
    CHECK(g.Step().state == State::downed);
    REQUIRE(g.sent.size() == 1);
    CHECK(g.sent[0].state == State::downed);
    // A long blip is no wipe; the bleed-out still ends it.
    g.connected = false;
    CHECK(g.Run(10 * kS).state == State::downed);
    CHECK_FALSE(g.Saw(Event::wiped));
    // Offline nobody is judged: spectating, and no respawn until connected.
    CHECK(g.Run(g.rules.BleedUs()).state == State::spectating);
    CHECK(g.Saw(Event::bled_out));
    CHECK(g.Run(10 * kS).state == State::spectating);
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK_FALSE(g.Saw(Event::respawned));
    CHECK(g.life == CoopDbno::kDownedLife);
}

TEST_CASE("dbno: the session is over while down or watching: up with the rules' hearts, no shield left") {
    for (const bool watching : {false, true}) {
        CAPTURE(watching);
        Game g;
        g.Down();
        if (watching) {
            g.Run(g.rules.BleedUs() + 2 * kFrame);
            REQUIRE(g.machine.Now() == State::spectating);
        }
        g.connected = false;
        g.session_over = true;
        // The last frame falls in a load: nothing to give the hearts to yet.
        g.life.reset();
        CHECK(g.Step().state == (watching ? State::spectating : State::downed));
        g.life = CoopDbno::kDownedLife;
        const Output o = g.Step();
        CHECK(o.state == State::up);
        CHECK(o.guard == Guard::off);
        CHECK(g.Saw(Event::got_up));
        CHECK(g.life == 12);
        // Solo from here: a hit that kills is the game's own.
        CHECK(g.Step(true).state == State::up);
    }
}

TEST_CASE("dbno: the session is over and the title is up: up with no hearts, the next save's life stands") {
    for (const bool watching : {false, true}) {
        CAPTURE(watching);
        Game g;
        g.Down();
        if (watching) {
            g.Run(g.rules.BleedUs() + 2 * kFrame);
            REQUIRE(g.machine.Now() == State::spectating);
        }
        g.connected = false;
        g.session_over = true;
        g.on_title = true;
        g.life.reset();
        const Output o = g.Step();
        CHECK(o.state == State::up);
        CHECK_FALSE(o.write_life.has_value());
        g.on_title = false;
        g.life = 28;  // another save
        g.Step();
        CHECK(g.life == 28);
    }
}

TEST_CASE("dbno: the session is over: the revive hearts are the host's last, not the default") {
    Rules host = On();
    host.revive_life = 20;
    CHECK(CoopDbno::EndRules(Rules{}, host, true).revive_life == 20);
    CHECK(CoopDbno::EndRules(Rules{}, host, false) == Rules{});
}

TEST_CASE("dbno: the session is over in a Trial of Courage run: the run's rules go on") {
    Game g;
    g.run.on = true;
    g.Down();
    g.connected = false;
    g.session_over = true;
    CHECK(g.Step().state != State::up);
}

TEST_CASE("dbno: nothing of ours is left on Link only when up, no shield and no hearts on the way") {
    CHECK(CoopDbno::Settled(State::up, Guard::off, false));
    CHECK_FALSE(CoopDbno::Settled(State::downed, Guard::off, false));
    CHECK_FALSE(CoopDbno::Settled(State::spectating, Guard::off, false));
    CHECK_FALSE(CoopDbno::Settled(State::out, Guard::off, false));
    CHECK_FALSE(CoopDbno::Settled(State::up, Guard::shielded, false));  // left just after a revive
    CHECK_FALSE(CoopDbno::Settled(State::up, Guard::off, true));
}

TEST_CASE("dbno: the host turns it off: the downed get up with the rules' hearts") {
    Game g;
    g.Down();
    g.rules.on = false;
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(o.guard == Guard::off);
    CHECK(g.Saw(Event::got_up));
    CHECK(g.life == 12);
    CHECK(g.sent.back() == proto::DbnoStatus{});
}

TEST_CASE("dbno: the game takes the life anyway (a script, a pit): out, with no write of ours") {
    Game g;
    g.Down();
    g.life = 0;
    const Output o = g.Step();
    CHECK(o.state == State::out);
    CHECK_FALSE(o.write_life);
    CHECK(g.Saw(Event::died));
    g.life = 12;
    CHECK(g.Step().state == State::up);
}

TEST_CASE("dbno: a load takes no time off, twenty seconds with no Link is the title screen") {
    Game g;
    g.Down();
    const std::uint64_t left = g.Step().left_us;
    g.life.reset();
    Output o = g.Run(15 * kS);
    CHECK(o.state == State::downed);
    CHECK(o.left_us == left);
    g.life = CoopDbno::kDownedLife;
    o = g.Run(kS);
    CHECK(o.state == State::downed);
    CHECK(o.left_us == doctest::Approx(static_cast<double>(left - kS)).epsilon(0.01));

    g.life.reset();
    g.events.clear();
    o = g.Run(20 * kS + kFrame);
    CHECK(o.state == State::up);
    CHECK(g.events.empty());
    CHECK_FALSE(o.write_life);
    CHECK(g.sent.back() == proto::DbnoStatus{});
}

TEST_CASE("dbno: a hitch counts as a quarter second at most") {
    Game g;
    g.rules.bleed_s = 10;
    g.Down();
    g.now += 30 * kS;  // the window was dragged
    const Output o = g.Step();
    CHECK(o.state == State::downed);
    CHECK(o.left_us == 10 * kS - CoopDbno::kMaxStepUs);
}

TEST_CASE("dbno: someone joins: a downed player says so again, one who is up says nothing") {
    Game g;
    g.Step();
    g.machine.TellAgain();
    g.Step();
    CHECK(g.sent.empty());
    g.Down();
    g.sent.clear();
    g.machine.TellAgain();
    g.Step();
    REQUIRE(g.sent.size() == 1);
    CHECK(g.sent[0].state == State::downed);
    g.Step();
    CHECK(g.sent.size() == 1);
}

TEST_CASE("dbno: every status the machine sends is one the codec takes") {
    Game g;
    g.rules.bleed_s = proto::kDbnoMaxBleedS;
    g.Down();
    g.RunHeld(2 * kS);
    g.Run(kS);
    g.RunHeld(6 * kS);
    REQUIRE(g.sent.size() > 20);
    for (const auto& s : g.sent) {
        std::vector<std::uint8_t> bytes;
        CHECK(proto::encode(proto::Message{s}, bytes) == proto::Error::none);
    }
}

TEST_CASE("dbno roster: the others' states, their time running down, and leaving") {
    CoopDbno::Roster roster;
    CHECK(roster.StateOf(2) == State::up);
    CHECK_FALSE(roster.Downed(2));
    roster.Set(proto::DbnoStatus{2, State::downed, 300, 0, 0, 50}, 5 * kS);
    roster.Set(proto::DbnoStatus{3, State::out, 0, 0, 0}, 5 * kS);
    roster.Set(proto::DbnoStatus{0, State::downed, 300, 0, 0, 50}, 5 * kS);    // no player: nothing
    roster.Set(proto::DbnoStatus{200, State::downed, 300, 0, 0, 50}, 5 * kS);
    CHECK(roster.StateOf(2) == State::downed);
    CHECK(roster.StateOf(3) == State::out);
    CHECK(roster.StateOf(0) == State::up);
    CHECK(roster.StateOf(200) == State::up);
    CHECK_FALSE(roster.Downed(3));
    const auto e = roster.Downed(2);
    REQUIRE(e);
    CHECK(CoopDbno::Roster::LeftUs(*e, 5 * kS) == 30 * kS);
    CHECK(CoopDbno::Roster::LeftUs(*e, 15 * kS) == 20 * kS);
    CHECK(CoopDbno::Roster::LeftUs(*e, 90 * kS) == 0);
    CHECK(CoopDbno::Roster::LeftUs(*e, 1 * kS) == 30 * kS);
    // While someone revives them it stands still.
    roster.Set(proto::DbnoStatus{2, State::downed, 300, 1, 40, 50}, 5 * kS);
    CHECK(CoopDbno::Roster::LeftUs(*roster.Downed(2), 15 * kS) == 30 * kS);

    roster.Left(2);
    CHECK(roster.StateOf(2) == State::up);
    roster.Clear();
    CHECK(roster.StateOf(3) == State::up);
}

TEST_CASE("dbno reviver: beside a downed player, holding sends five times a second and letting go says so") {
    CoopDbno::Reviver r;
    const std::optional<std::string> scene = "spot00";
    const std::vector<CoopDbno::Fallen> fallen{{2, "spot00", {1, 0, 0}}};
    std::uint64_t now = kS;
    // In reach, not holding: the prompt, and A is ours.
    auto o = r.Frame(now, true, false, {0, 0, 0}, scene, fallen);
    CHECK(o.target == 2);
    CHECK_FALSE(o.holding);
    CHECK_FALSE(o.send);
    CHECK(r.TakesButton());

    int sends = 0;
    for (int i = 0; i < 20; ++i) {  // one second
        now += kFrame;
        o = r.Frame(now, true, true, {0, 0, 0}, scene, fallen);
        CHECK(o.holding);
        if (o.send) {
            CHECK(*o.send == proto::DbnoRevive{0, 2, true});
            ++sends;
        }
    }
    CHECK(sends == 5);

    now += kFrame;
    o = r.Frame(now, true, false, {0, 0, 0}, scene, fallen);
    REQUIRE(o.send);
    CHECK(*o.send == proto::DbnoRevive{0, 2, false});
    CHECK_FALSE(o.holding);
    CHECK(o.target == 2);
    now += kFrame;
    CHECK_FALSE(r.Frame(now, true, false, {0, 0, 0}, scene, fallen).send);
}

TEST_CASE("dbno reviver: nobody in reach, another scene, or not able: no target and A is the game's") {
    CoopDbno::Reviver r;
    const std::optional<std::string> scene = "spot00";
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, scene, {}).target == 0);
    CHECK_FALSE(r.TakesButton());
    const std::vector<CoopDbno::Fallen> far{{2, "spot00", {2.6f, 0, 0}}};
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, scene, far).target == 0);
    const std::vector<CoopDbno::Fallen> above{{2, "spot00", {1, 2.1f, 0}}};
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, scene, above).target == 0);
    const std::vector<CoopDbno::Fallen> elsewhere{{2, "spot01", {1, 0, 0}}};
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, scene, elsewhere).target == 0);
    const std::vector<CoopDbno::Fallen> near{{2, "spot00", {1, 0, 0}}};
    CHECK(r.Frame(kS, false, true, {0, 0, 0}, scene, near).target == 0);  // we are down, or in a cutscene
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, std::nullopt, near).target == 0);
    CHECK_FALSE(r.Frame(kS, true, true, {0, 0, 0}, scene, {}).send);
}

TEST_CASE("dbno reviver: a downed player in the other era's scene of our place is a target (row 221)") {
    CoopDbno::Reviver r;
    const std::optional<std::string> scene = "Graveyard_Adult";
    const std::vector<CoopDbno::Fallen> child{{2, "Graveyard_Child", {1, 0, 0}}};
    CHECK(r.Frame(kS, true, true, {0, 0, 0}, scene, child).target == 2);
    CoopDbno::Reviver q;
    const std::vector<CoopDbno::Fallen> elsewhere{{2, "Kakariko_Child", {1, 0, 0}}};
    CHECK(q.Frame(kS, true, true, {0, 0, 0}, scene, elsewhere).target == 0);
}

TEST_CASE("dbno reviver: the nearest is the target, it stays ours a little past the reach, a change lets go first") {
    CoopDbno::Reviver r;
    const std::optional<std::string> scene = "spot00";
    std::vector<CoopDbno::Fallen> fallen{{2, "spot00", {2, 0, 0}}, {3, "spot00", {1, 0, 0}}};
    std::uint64_t now = kS;
    auto o = r.Frame(now, true, true, {0, 0, 0}, scene, fallen);
    CHECK(o.target == 3);
    REQUIRE(o.send);
    CHECK(o.send->target == 3);

    // 3 crawls to 2.8 m: past the reach, within the keep.
    fallen[1].position = {2.8f, 0, 0};
    now += kFrame;
    o = r.Frame(now, true, true, {0, 0, 0}, scene, fallen);
    CHECK(o.target == 3);
    CHECK(o.holding);

    // And on to 3.2 m: let go of 3, then hold 2.
    fallen[1].position = {3.2f, 0, 0};
    now += kFrame;
    o = r.Frame(now, true, true, {0, 0, 0}, scene, fallen);
    REQUIRE(o.send);
    CHECK(*o.send == proto::DbnoRevive{0, 3, false});
    CHECK(o.target == 2);
    CHECK_FALSE(o.holding);
    now += kFrame;
    o = r.Frame(now, true, true, {0, 0, 0}, scene, fallen);
    REQUIRE(o.send);
    CHECK(*o.send == proto::DbnoRevive{0, 2, true});

    // We go down ourselves while holding: let go.
    now += kFrame;
    o = r.Frame(now, false, true, {0, 0, 0}, scene, fallen);
    REQUIRE(o.send);
    CHECK(*o.send == proto::DbnoRevive{0, 2, false});
    CHECK(o.target == 0);
    CHECK_FALSE(r.TakesButton());

    // A tie goes to the lower number.
    r.Reset();
    const std::vector<CoopDbno::Fallen> tie{{5, "spot00", {1, 0, 0}}, {4, "spot00", {-1, 0, 0}}};
    CHECK(r.Frame(now, true, false, {0, 0, 0}, scene, tie).target == 4);
}

TEST_CASE("dbno pad: a downed player keeps pause, the camera and a slow stick, a reviver loses A only") {
    using CoopDbno::Pad;
    namespace pad = CoopDbno::pad;
    const std::uint64_t everything = 0xFFFFFFull;
    const Pad in{everything, {32767, -32767, 1000, -2000}};
    const Pad down = CoopDbno::DownedPad(in);
    CHECK(down.buttons == (pad::plus | pad::minus | pad::stick_l_dirs | pad::stick_r_dirs));
    CHECK(down.stick[0] == 32767 * 30 / 100);
    CHECK(down.stick[1] == -32767 * 30 / 100);
    CHECK(down.stick[2] == 1000);
    CHECK(down.stick[3] == -2000);
    CHECK((down.buttons & pad::a) == 0);

    const Pad rev = CoopDbno::ReviverPad(in);
    CHECK(rev.buttons == (everything & ~pad::revive));
    // design-form-buttons-0143 R5a: with the forms' swap strip open B is the strip's cancel: the read goes on whole.
    CHECK(CoopDbno::ReviverPadFor(in, false) == rev);
    CHECK(CoopDbno::ReviverPadFor(in, true) == in);
    // Row 317: the revive button is B (one source, pad::revive; the screen's word kReviveButtonName); A goes to the
    // game beside a downed teammate (its Lift), and B does not.
    CHECK(pad::revive == pad::b);
    CHECK(pad::b == (1ull << 1));
    CHECK(std::string(pad::kReviveButtonName) == "B");
    CHECK((rev.buttons & pad::a) != 0);
    CHECK((rev.buttons & pad::b) == 0);
    CHECK(rev.stick == in.stick);
    CHECK(CoopDbno::DownedPad(Pad{}) == Pad{});

    // Issue 337: in the game's own crawl the stick is whole (its own crawl speed); buttons as before.
    const Pad crawl = CoopDbno::DownedPad(in, true);
    CHECK(crawl.buttons == down.buttons);
    CHECK(crawl.stick == in.stick);

    // U13 (report 530): downed with the free Ocarina out, B (its put-away) pulses to the game whatever the player
    // holds: pressed for kOcarinaPutAwayHeld reads, let go for the rest of each kOcarinaPutAwayPeriod; else DownedPad.
    for (std::uint32_t read = 0; read < 3 * CoopDbno::kOcarinaPutAwayPeriod; ++read) {
        const bool b_on = read % CoopDbno::kOcarinaPutAwayPeriod < CoopDbno::kOcarinaPutAwayHeld;
        for (const Pad& from : {in, Pad{}}) {
            const Pad oc = CoopDbno::DownedOcarinaPad(from, read);
            CHECK(((oc.buttons & pad::b) != 0) == b_on);
            CHECK((oc.buttons & ~pad::b) == CoopDbno::DownedPad(from).buttons);
            CHECK(oc.stick == CoopDbno::DownedPad(from).stick);
            CHECK((oc.buttons & pad::a) == 0);
        }
    }
    static_assert(CoopDbno::kOcarinaPutAwayHeld > 0 && CoopDbno::kOcarinaPutAwayHeld < CoopDbno::kOcarinaPutAwayPeriod);
}

TEST_CASE("dbno rules: the server's message, and the host's ask kept within the limits") {
    const Rules r = CoopDbno::RulesOf(proto::DbnoMode{2, true, 60, 25, 8});
    CHECK(r.on);
    CHECK(r.set_by == 2);
    CHECK(r.BleedUs() == 60 * kS);
    CHECK(r.ReviveUs() == 2'500'000);
    CHECK(r.revive_life == 8);
    CHECK_FALSE(Rules{}.on);  // off until the server says

    CHECK(r.boss_grow == proto::kDbnoBossGrowDefault);
    CHECK(CoopDbno::RulesOf(proto::DbnoMode{2, true, 60, 25, 8, 0}).boss_grow == 0);
    CHECK(CoopDbno::Ask(true, 60, 25, 8, 25) == proto::DbnoMode{0, true, 60, 25, 8});
    CHECK(CoopDbno::Ask(false, 0, 0, 0, 0) ==
          proto::DbnoMode{0, false, proto::kDbnoMinBleedS, proto::kDbnoMinReviveTenths,
                          proto::kDbnoMinReviveLife, 0});
    CHECK(CoopDbno::Ask(true, 100000, 100000, 100000, 100000) ==
          proto::DbnoMode{0, true, proto::kDbnoMaxBleedS, proto::kDbnoMaxReviveTenths,
                          proto::kDbnoMaxReviveLife, proto::kDbnoMaxBossGrow});
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{CoopDbno::Ask(true, -5, -5, -5, -5)}, bytes) == proto::Error::none);
}

TEST_CASE("dbno chat command: /dbno shows, on and off and the three numbers change, the rest is chat or bad") {
    using CoopDbno::Command;
    using CoopDbno::Parse;
    CHECK_FALSE(Parse("hello"));
    CHECK_FALSE(Parse("/dbnox on"));
    CHECK_FALSE(Parse("/pvp on"));
    REQUIRE(Parse("/dbno"));
    CHECK(Parse("  /DBNO  ")->kind == Command::Kind::show);

    auto c = Parse("/dbno on");
    REQUIRE(c);
    CHECK(c->kind == Command::Kind::change);
    CHECK(c->on == true);
    CHECK(Parse("/dbno OFF")->on == false);
    CHECK(Parse("/dbno no")->on == false);

    CHECK(Parse("/dbno time 60")->bleed_s == 60);
    CHECK(Parse("/dbno hold 2.5")->revive_tenths == 25);
    CHECK(Parse("/dbno hold 3")->revive_tenths == 30);
    CHECK(Parse("/dbno hearts 3")->revive_life == 12);
    CHECK(Parse("/dbno hearts 0.5")->revive_life == 2);
    CHECK(Parse("/dbno hearts 1.25")->revive_life == 5);
    CHECK(Parse("/dbno   Hearts    2 ")->revive_life == 8);

    for (const char* bad : {"/dbno maybe", "/dbno time", "/dbno time x", "/dbno time 2.5", "/dbno time -3",
                            "/dbno hold 2.55", "/dbno hearts 1.1", "/dbno hearts 1.", "/dbno hearts .5",
                            "/dbno time 99999", "/dbno speed 3", "/dbno time 3 4", "/dbno boss", "/dbno boss maybe"}) {
        CAPTURE(bad);
        REQUIRE(Parse(bad));
        CHECK(Parse(bad)->kind == Command::Kind::bad);
    }

    // A change keeps the rest as the session has it, within the limits.
    Rules now = On();
    now.bleed_s = 90;
    CHECK(CoopDbno::Applied(now, *Parse("/dbno hearts 5")) == proto::DbnoMode{0, true, 90, 50, 20});
    CHECK(CoopDbno::Applied(now, *Parse("/dbno off")) == proto::DbnoMode{0, false, 90, 50, 12});
    CHECK(CoopDbno::Applied(now, *Parse("/dbno time 5")).bleed_s == proto::kDbnoMinBleedS);
    // design-dbno-boss-revive-grow-0142: the boss-fight growth on or off, the rest kept.
    CHECK(Parse("/dbno boss off")->boss == false);
    CHECK(Parse("/dbno Boss ON")->boss == true);
    CHECK(CoopDbno::Applied(now, *Parse("/dbno boss off")) == proto::DbnoMode{0, true, 90, 50, 12, 0});
    now.boss_grow = 0;
    CHECK(CoopDbno::Applied(now, *Parse("/dbno boss on")).boss_grow == proto::kDbnoBossGrowDefault);
    CHECK(CoopDbno::Applied(now, *Parse("/dbno hearts 5")).boss_grow == 0);
}

TEST_CASE("dbno texts: the clock, the rules, our own notices and the others'") {
    CHECK(CoopDbno::Clock(45 * kS) == "0:45");
    CHECK(CoopDbno::Clock(44 * kS + 1) == "0:45");  // rounds up: 0:00 only at the end
    CHECK(CoopDbno::Clock(65 * kS) == "1:05");
    CHECK(CoopDbno::Clock(0) == "0:00");

    CHECK(CoopDbno::RulesLine(Rules{}, 1, "") == "Down but not out is off: at no hearts you die");
    CHECK(CoopDbno::RulesLine(On(), 1, "") ==
          "Down but not out is on: 0:45 to be revived, hold B 5 s, back with 3 hearts, longer in boss fights");
    Rules r = On();
    r.revive_tenths = 25;
    r.revive_life = 2;
    r.set_by = 2;
    r.boss_grow = 0;
    CHECK(CoopDbno::RulesLine(r, 1, "Saria") ==
          "Down but not out is on: 0:45 to be revived, hold B 2.5 s, back with 1/2 heart (Saria changed it)");
    CHECK(CoopDbno::RulesLine(r, 2, "Saria").ends_with("(you changed it)"));

    CHECK(CoopDbno::OwnLine(Event::went_down, "") == "You are down. A teammate can revive you");
    CHECK(CoopDbno::OwnLine(Event::revived, "Mido") == "Mido revived you");
    CHECK(CoopDbno::OwnLine(Event::revived, "") == "A teammate revived you");
    CHECK(CoopDbno::OwnLine(Event::bled_out, ""));
    CHECK(CoopDbno::OwnLine(Event::wiped, ""));
    CHECK(CoopDbno::OwnLine(Event::got_up, ""));
    CHECK_FALSE(CoopDbno::OwnLine(Event::died, ""));
    CHECK_FALSE(CoopDbno::OwnLine(Event::back, ""));
    // The banner: the lines of being down or watching are said by the held line (bled_out, gave_up, boss_watch,
    // went_down), the rest are ordinary pages.
    using CoopDbno::BannerUse;
    for (const std::string_view by : {"", "Saria"}) {
        for (const Event e : {Event::went_down, Event::bled_out, Event::gave_up, Event::boss_watch}) {
            CHECK(CoopDbno::BannerUseOf(*CoopDbno::OwnLine(e, by)) == BannerUse::held);
        }
        for (const Event e : {Event::revived, Event::respawned, Event::wiped, Event::got_up}) {
            CHECK(CoopDbno::BannerUseOf(*CoopDbno::OwnLine(e, by)) == BannerUse::page);
        }
    }
    CHECK(CoopDbno::BannerUseOf("Saria is down: hold B beside them to revive") == BannerUse::page);

    const proto::DbnoStatus down{2, State::downed, 450, 0, 0};
    const proto::DbnoStatus held{2, State::downed, 450, 3, 200};
    const proto::DbnoStatus up{2, State::up, 0, 0, 0};
    const proto::DbnoStatus out{2, State::out, 0, 0, 0};
    CHECK(CoopDbno::TheirLine(std::nullopt, down, "Saria", "") == "Saria is down: hold B beside them to revive");
    CHECK(CoopDbno::TheirLine(up, down, "", "") == "P2 is down: hold B beside them to revive");
    CHECK_FALSE(CoopDbno::TheirLine(down, held, "Saria", "Mido"));  // still down: no news
    CHECK(CoopDbno::TheirLine(held, up, "Saria", "Mido") == "Mido revived Saria");
    CHECK(CoopDbno::TheirLine(held, up, "Saria", "") == "P3 revived Saria");
    CHECK(CoopDbno::TheirLine(down, up, "Saria", "") == "Saria is up again");
    CHECK(CoopDbno::TheirLine(down, out, "Saria", "") == "Saria is out");
    CHECK_FALSE(CoopDbno::TheirLine(out, up, "Saria", ""));
    CHECK_FALSE(CoopDbno::TheirLine(std::nullopt, up, "Saria", ""));
}

TEST_CASE("dbno: the rules lower the life through the game's own step, never less than it takes") {
    using CoopDbno::Lowered;
    CHECK(Lowered(5, 0, -1) == 0);   // nothing wanted
    CHECK(Lowered(5, 2, -1) == 2);
    CHECK(Lowered(5, 0, 1) == 4);    // a downed Link healed to 5: back to a quarter
    CHECK(Lowered(5, 0, 0) == 5);    // out: all of it, the game's death
    CHECK(Lowered(5, 5, 0) == 5);
    CHECK(Lowered(5, 8, 1) == 8);    // the game takes more already
    CHECK(Lowered(1, 0, 1) == 0);    // already there
    CHECK(Lowered(1, 0, 3) == 0);    // a raise is not this step's (it is written)
}

TEST_CASE("dbno: a lowering the Life step does not take in a quarter second is written instead") {
    CoopDbno::Lowering l;
    const std::uint64_t t0 = 1'000'000;
    CHECK_FALSE(l.Ask(0, t0));
    CHECK(l.Take() == 0);  // the step took it
    CHECK(l.Take() == -1);
    CHECK_FALSE(l.Ask(0, t0 + 100'000));  // asked again: a new wait
    CHECK_FALSE(l.Ask(0, t0 + 200'000));
    CHECK(l.Ask(0, t0 + 100'000 + CoopDbno::kTakeWaitUs) == std::optional<std::int32_t>{0});
    CHECK(l.Take() == -1);  // written: the step has nothing left to do
    CHECK_FALSE(l.Ask(1, t0 + 400'000));
    l.Drop();
    CHECK(l.Take() == -1);
    CHECK_FALSE(l.Ask(1, t0 + 900'000));  // after a drop the wait starts again
}

// --- Spectating (row 113 parts 3 to 5) ---

namespace {

// Down, then bled out: spectating.
void Spectate(Game& g) {
    g.rules.bleed_s = 10;
    g.Down();
    g.Run(10 * kS);
    REQUIRE(g.machine.Now() == State::spectating);
}

Teammate Threatened(Teammate t, CoopDbno::Threat threat) {
    t.threat = threat;
    return t;
}

std::vector<std::uint8_t> Encoded(const proto::Message& m, proto::Error want = proto::Error::none) {
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(m, bytes) == want);
    return bytes;
}

}  // namespace

TEST_CASE("dbno spectate: back up beside the one watched once no enemy is near, with the continue's hearts") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::enemy)};
    Spectate(g);
    // A fight goes on near them: no respawn however long.
    CHECK(g.Run(20 * kS).state == State::spectating);
    CHECK_FALSE(g.Saw(Event::respawned));
    // Cleared: kQuietUs later, up beside them.
    g.team[0].threat = CoopDbno::Threat::clear;
    CHECK(g.Run(CoopDbno::kQuietUs - kFrame).state == State::spectating);
    g.events.clear();
    // First our Link is moved beside them (still spectating), then up.
    const Output asked = g.Step();
    CHECK(asked.state == State::spectating);
    CHECK(asked.move_beside == 2);
    CHECK_FALSE(g.Saw(Event::respawned));
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(o.by == 2);
    CHECK(g.beside_asks == 1);
    CHECK(g.entrance_asks == 0);
    CHECK(g.Saw(Event::respawned));
    CHECK(g.life == CoopDbno::kRespawnLife);
    CHECK(o.guard == Guard::shielded);  // the mercy after coming back
    CHECK(g.sent.back() == proto::DbnoStatus{});
    CHECK(CoopDbno::OwnLine(Event::respawned, "Saria") == "No enemy is near: you are back beside Saria");
}

TEST_CASE("dbno spectate: an enemy near anyone up in the watched one's scene holds the respawn") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::clear),
              Threatened(Mate(3, {35, 0, 0}), CoopDbno::Threat::enemy),
              Threatened(Mate(4, {0, 0, 0}, State::up, "elsewhere"), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.Run(10 * kS).state == State::spectating);
    // Player 4's fight is in another scene: it does not count.
    g.team[1].threat = CoopDbno::Threat::clear;
    CHECK(g.Run(CoopDbno::kQuietUs + kFrame).state == State::up);
}

TEST_CASE("dbno spectate: an unknown threat (none heard) never traps anyone") {
    Game g;
    g.team = {Mate(2, {30, 0, 0})};
    Spectate(g);
    g.Run(CoopDbno::kSpectateMinUs + 2 * kFrame);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::respawned));
}

TEST_CASE("dbno spectate: respawn hearts are capped at the player's own") {
    Game g;
    g.max_life = 8;
    g.team = {Mate(2)};
    Spectate(g);
    g.Run(CoopDbno::kSpectateMinUs + 2 * kFrame);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.life == 8);
}

TEST_CASE("dbno spectate: the first pick takes the other era's scene of our place as ours (row 221)") {
    Game g;
    g.scene = "Graveyard_Child";
    g.position = {0, 0, 0};
    g.team = {Threatened(Mate(2, {40, 0, 0}, State::up, "Graveyard_Child"), CoopDbno::Threat::enemy),
              Threatened(Mate(4, {10, 0, 0}, State::up, "Graveyard_Adult"), CoopDbno::Threat::enemy),
              Threatened(Mate(5, {3, 0, 0}, State::up, "Kakariko_Child"), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.Step().watching == 4);  // nearest up in our place (5 is in another place)
}

TEST_CASE("dbno spectate: the first pick is the nearest in our scene, and A goes round the players still up") {
    Game g;
    g.position = {0, 0, 0};
    g.team = {Threatened(Mate(5, {3, 0, 0}, State::up, "other"), CoopDbno::Threat::enemy),
              Threatened(Mate(2, {40, 0, 0}), CoopDbno::Threat::enemy),
              Threatened(Mate(4, {10, 0, 0}), CoopDbno::Threat::enemy),
              Threatened(Mate(3, {1, 0, 0}, State::downed), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.Step().watching == 4);  // nearest up in our scene (3 is down, 5 elsewhere)
    // Row 318: A goes round the nearby ones only (5 is elsewhere: never watched).
    auto next = [&g] {
        g.now += kFrame;
        Input in;
        in.now_us = g.now;
        in.rules = g.rules;
        in.connected = true;
        in.guard_live = true;
        in.life = g.life;
        in.max_life = g.max_life;
        in.scene = g.scene;
        in.position = g.position;
        in.team = g.team;
        in.next = true;
        return g.machine.Frame(in).watching;
    };
    CHECK(next() == 2);  // round again, by number: 2, 4
    CHECK(next() == 4);
    CHECK(next() == 2);
    CHECK(next() == 4);
    CHECK(g.Step().watching == 4);  // no press: stays
    // The one watched goes down: the next pick.
    g.team[2].state = State::downed;
    CHECK(g.Step().watching == 2);
}

TEST_CASE("dbno spectate: nobody left up: out in every game (each runs its own Game Over)") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::enemy), Mate(3, {31, 0, 0}, State::downed)};
    Spectate(g);
    g.team[0].state = State::out;  // the last one standing died
    g.events.clear();
    CHECK(g.Run(CoopDbno::kWipeGraceUs - kFrame).state == State::spectating);
    const Output o = g.Step();
    CHECK(o.state == State::out);
    CHECK(g.Saw(Event::wiped));
    CHECK(g.life == 0);  // through the game's own Life step: its death and Game Over
    CHECK(g.sent.back().state == State::out);
}

TEST_CASE("dbno: the last one standing dies the game's death and says out, so the others wipe") {
    Game g;
    g.team = {Mate(2, {5, 0, 0}, State::spectating)};
    CHECK(g.Step().guard == Guard::off);  // nobody else up: the game's own rules
    g.life = 0;
    CHECK(g.Run(kS).state == State::up);  // its death runs; a fairy could still save him
    CHECK(g.sent.empty());
    g.life.reset();  // the Game Over screen: no Link
    CHECK(g.Run(kS).state == State::up);  // row 350: no Link to read is not a death
    CHECK_FALSE(g.Saw(Event::died));
    g.game_over = true;  // its Try Again saves the last state (patch 0024)
    const Output o = g.Step();
    CHECK(o.state == State::out);
    CHECK(g.Saw(Event::died));
    CHECK(g.sent.back().state == State::out);
    // Try Again (the host's save, patch 0024): alive, up again.
    g.life.reset();
    g.Run(kS);
    g.life = 12;
    CHECK(g.Step().state == State::up);
    CHECK(g.Saw(Event::back));
}

TEST_CASE("dbno: solo, or the mode off, a death is the game's alone and nothing is sent") {
    Game g;
    g.connected = false;
    g.team.clear();
    g.life = 0;
    CHECK(g.Step().state == State::up);
    g.connected = true;
    g.rules.on = false;
    CHECK(g.Step().state == State::up);
    CHECK(g.sent.empty());
    CHECK(g.events.empty());
}

TEST_CASE("dbno spectate: the host turns the mode off: up again where he lies") {
    Game g;
    g.team = {Threatened(Mate(2), CoopDbno::Threat::enemy)};
    Spectate(g);
    g.rules.on = false;
    CHECK(g.Step().state == State::up);
    CHECK(g.Saw(Event::got_up));
    CHECK(g.life == g.rules.revive_life);
}

TEST_CASE("dbno spectate: no revive holds count while spectating") {
    Game g;
    g.team = {Threatened(Mate(1, {1, 0, 0}), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.RunHeld(10 * kS).state == State::spectating);
    CHECK_FALSE(g.Saw(Event::revived));
}

TEST_CASE("dbno spectate: the pad keeps the camera stick and the pause buttons only") {
    using CoopDbno::Pad;
    namespace pad = CoopDbno::pad;
    Pad in;
    in.buttons = pad::a | pad::plus | pad::minus | pad::stick_l_dirs | pad::stick_r_dirs | (1ull << 4);
    in.stick = {30000, -20000, 1000, -2000};
    const Pad out = CoopDbno::SpectatorPad(in);
    CHECK(out.buttons == (pad::plus | pad::minus | pad::stick_r_dirs));
    CHECK(out.stick == std::array<std::int32_t, 4>{0, 0, 1000, -2000});
}

TEST_CASE("fix-ganon-p2-starter-0144 P2: downed or spectating, our own event gets the whole pad, else the rules") {
    using CoopDbno::Pad;
    namespace pad = CoopDbno::pad;
    Pad in;
    in.buttons = pad::a | pad::b | pad::plus | pad::stick_l_dirs | (1ull << 4);
    in.stick = {30000, -20000, 1000, -2000};
    // Our own event (the Master Sword's Draw prompt): A reaches the game, downed or spectating.
    CHECK(CoopDbno::DownOrWatchPad(State::spectating, true, in) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::downed, true, in) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::downed, true, in, true) == in);
    // No event of ours (none, or another player's replayed here): the rules' pads as before, A dropped.
    CHECK(CoopDbno::DownOrWatchPad(State::spectating, false, in) == CoopDbno::SpectatorPad(in));
    CHECK((CoopDbno::DownOrWatchPad(State::spectating, false, in).buttons & pad::a) == 0);
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in) == CoopDbno::DownedPad(in));
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in, true) == CoopDbno::DownedPad(in, true));
    CHECK((CoopDbno::DownOrWatchPad(State::downed, false, in).buttons & pad::a) == 0);
    // Up: the read as it is.
    CHECK(CoopDbno::DownOrWatchPad(State::up, false, in) == in);
}

// fix-menu-while-down-0144 (rca-menu-after-pick-0144, RC fault 18): a downed or spectating player's pad stage gave the
// game only + / - and the stick bits, also under a game menu, so the R our Multiplayer tab passes on never reached the
// Map's sequence (and no + menu row moved). Under a game menu the read goes whole; outside it the rules' masks as before.
namespace {
constexpr std::uint64_t kPadR = 1ull << 7;   // nn::hid R (the - menu's Multiplayer tab, the Map's TrigR)
constexpr std::uint64_t kPadZr = 1ull << 9;
constexpr std::uint64_t kPadUp = 1ull << 13;  // the D-pad (a + menu row)
}  // namespace

TEST_CASE("fix-menu-while-down-0144: under a game menu, downed or spectating, the game gets the whole read") {
    using CoopDbno::Pad;
    namespace pad = CoopDbno::pad;
    Pad in;
    in.buttons = kPadR | kPadZr | kPadUp | pad::a | pad::b | pad::plus | pad::minus | pad::stick_l_dirs;
    in.stick = {30000, -20000, 1000, -2000};
    // Today's rules (no menu): R, ZR, the D-pad, A and B never reach the game.
    CHECK((CoopDbno::DownOrWatchPad(State::spectating, false, in).buttons & (kPadR | kPadZr | kPadUp)) == 0);
    CHECK((CoopDbno::DownOrWatchPad(State::downed, false, in).buttons & (kPadR | kPadZr | kPadUp)) == 0);
    // menu = false: byte for byte the rules' pads (the default too).
    CHECK(CoopDbno::DownOrWatchPad(State::spectating, false, in, false, false) == CoopDbno::SpectatorPad(in));
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in, false, false) == CoopDbno::DownedPad(in));
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in, true, false) == CoopDbno::DownedPad(in, true));
    // Under a game menu: the whole read (R for the Multiplayer tab, the D-pad and A on a menu row).
    CHECK(CoopDbno::DownOrWatchPad(State::spectating, false, in, false, true) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in, false, true) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::downed, false, in, true, true) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::up, false, in, false, true) == in);
    CHECK(CoopDbno::DownOrWatchPad(State::spectating, true, in, false, true) == in);
}

TEST_CASE("fix-menu-while-down-0144: a button pressed under a game menu is the menu's until let go") {
    CoopDbno::MenuPress p;
    // No menu: the button as it is held.
    CHECK_FALSE(p.Step(false, false));
    CHECK(p.Step(true, false));
    CHECK(p.Step(true, false));
    CHECK_FALSE(p.Step(false, false));
    // Under the menu: never ours.
    CHECK_FALSE(p.Step(true, true));
    CHECK_FALSE(p.Step(true, true));
    // Held over the close: still not ours, until let go; then a new press is.
    CHECK_FALSE(p.Step(true, false));
    CHECK_FALSE(p.Step(true, false));
    CHECK_FALSE(p.Step(false, false));
    CHECK(p.Step(true, false));
    // Held from before the menu came up: the menu's from then on (no give up running on over a menu).
    CHECK_FALSE(p.Step(true, true));
    CHECK_FALSE(p.Step(true, false));
    // Pressed and let go under the menu: nothing held over the close.
    CoopDbno::MenuPress q;
    CHECK_FALSE(q.Step(true, true));
    CHECK_FALSE(q.Step(false, true));
    CHECK_FALSE(q.Step(false, false));
    CHECK(q.Step(true, false));
}

TEST_CASE("fix-menu-while-down-0144: the log's order: up, pick closed, downed, spectating, menu up, R, menu down") {
    using CoopDbno::Pad;
    namespace pad = CoopDbno::pad;
    CoopDbno::MenuPress a;
    bool was = false;
    int next = 0, give_up = 0;
    // One pad read: what the game gets, and the rules' A (Frame: next player / give up from the held A).
    auto read = [&](State s, bool menu, std::uint64_t buttons) {
        Pad in;
        in.buttons = buttons;
        in.stick = {12000, 0, 500, 0};
        const bool down_or_watch = s == State::downed || s == State::spectating;
        const bool button = a.Step((buttons & pad::a) != 0, menu && down_or_watch);
        if (s == State::spectating && button && !was) ++next;
        if (s == State::downed && button) ++give_up;
        was = button;
        return CoopDbno::DownOrWatchPad(s, false, in, false, menu);
    };
    // Up (after the pick screen closed): R reaches the game, menu or not.
    CHECK((read(State::up, false, kPadR).buttons & kPadR) != 0);
    CHECK((read(State::up, true, kPadR).buttons & kPadR) != 0);
    // Downed, then spectating, no menu: R never reaches the game (today's rules, kept).
    CHECK((read(State::downed, false, kPadR).buttons & kPadR) == 0);
    CHECK((read(State::spectating, false, kPadR).buttons & kPadR) == 0);
    // The - menu up while spectating: an R tap over 25 reads reaches the game on every read.
    for (int i = 0; i < 25; ++i) {
        CHECK((read(State::spectating, true, kPadR | pad::minus).buttons & kPadR) != 0);
    }
    // A on a menu row (End run): the game's, never 'next player'; held over the menu's close: no next either.
    for (int i = 0; i < 5; ++i) {
        CHECK((read(State::spectating, true, pad::a).buttons & pad::a) != 0);
    }
    CHECK((read(State::spectating, false, pad::a).buttons & pad::a) == 0);
    CHECK((read(State::spectating, false, pad::a).buttons & pad::a) == 0);
    CHECK(next == 0);
    // Menu down: the masks are back, and a new A is 'next player' again.
    Pad masked;
    masked.buttons = kPadR;
    masked.stick = {12000, 0, 500, 0};
    CHECK(read(State::spectating, false, kPadR) == CoopDbno::SpectatorPad(masked));
    read(State::spectating, false, pad::a);
    CHECK(next == 1);
    // Downed under a menu: A is the menu's, no give up; held over the close: still none.
    read(State::downed, false, 0);
    read(State::downed, true, pad::a);
    read(State::downed, false, pad::a);
    CHECK(give_up == 0);
}

TEST_CASE("dbno spectate: the others' lines") {
    const proto::DbnoStatus down{2, State::downed, 100, 0, 0};
    const proto::DbnoStatus watching{2, State::spectating, 0, 0, 0};
    const proto::DbnoStatus up{2, State::up, 0, 0, 0};
    CHECK(CoopDbno::TheirLine(down, watching, "Saria", "") == "Saria is watching: back once no enemy is near");
    CHECK(CoopDbno::TheirLine(watching, up, "Saria", "") == "Saria is up again");
    CHECK(CoopDbno::OwnLine(Event::bled_out, "Mido")->find("you watch Mido") != std::string::npos);
}

TEST_CASE("dbno threat: enemies near, level and height") {
    const Vec3 self{0, 0, 0};
    CHECK_FALSE(CoopDbno::AnyNear(self, std::vector<Vec3>{}));
    CHECK(CoopDbno::AnyNear(self, std::vector<Vec3>{{10, 1, 10}}));
    CHECK_FALSE(CoopDbno::AnyNear(self, std::vector<Vec3>{{20, 0, 0}}));  // fled out of range
    CHECK_FALSE(CoopDbno::AnyNear(self, std::vector<Vec3>{{1, 20, 0}}));  // another floor
    CHECK_FALSE(CoopDbno::AnyNear(self, std::vector<Vec3>{{NAN, 0, 0}}));
}

TEST_CASE("dbno threat: told on a change and every few seconds, only while able") {
    CoopDbno::ThreatTeller t;
    const std::uint64_t t0 = 5 * kS;
    CHECK_FALSE(t.Frame(t0, false, true));
    auto a = t.Frame(t0, true, true);
    REQUIRE(a);
    CHECK(a->enemy_near);
    CHECK_FALSE(t.Frame(t0 + kS, true, true));
    a = t.Frame(t0 + kS + kFrame, true, false);  // a change: at once
    REQUIRE(a);
    CHECK_FALSE(a->enemy_near);
    CHECK_FALSE(t.Frame(t0 + 2 * kS, true, false));
    CHECK(t.Frame(t0 + kS + kFrame + CoopDbno::kThreatSendUs, true, false));  // again
    CHECK_FALSE(t.Frame(t0 + 10 * kS, false, false));
    CHECK(t.Frame(t0 + 10 * kS + kFrame, true, false));  // able again: at once
}

TEST_CASE("dbno threat: DBNO_THREAT and the spectating state through the codec") {
    for (const bool value : {false, true}) {
        const auto bytes = Encoded(proto::Message{proto::DbnoThreat{3, value}});
        proto::Message back;
        REQUIRE(proto::decode(bytes, back) == proto::Error::none);
        CHECK(std::get<proto::DbnoThreat>(back) == proto::DbnoThreat{3, value});
        CHECK(proto::type_of(back) == proto::MessageType::dbno_threat);
        CHECK(proto::channel_of(back) == proto::kChannelSession);
    }
    auto bad = Encoded(proto::Message{proto::DbnoThreat{3, true}});
    bad.back() = 2;  // neither 0 nor 1
    proto::Message back;
    CHECK(proto::decode(bad, back) == proto::Error::bad_value);
    // Spectating carries no time, reviver or progress.
    Encoded(proto::Message{proto::DbnoStatus{2, State::spectating, 10, 0, 0}}, proto::Error::bad_value);
    auto st = Encoded(proto::Message{proto::DbnoStatus{2, State::spectating, 0, 0, 0}});
    REQUIRE(st.size() >= 5);
    st[st.size() - 5] = 4;  // a state past spectating
    CHECK(proto::decode(st, back) == proto::Error::bad_value);
}

TEST_CASE("dbno spectate: the move beside them refused: the entrance, then up there") {
    Game g;
    g.team = {Mate(2, {30, 0, 0})};
    g.beside_result = CoopDbno::Moved::failed;
    Spectate(g);
    std::uint8_t by = 0xFF;
    for (std::uint64_t t = 0; t < CoopDbno::kSpectateMinUs + 3 * kFrame; t += kFrame) {
        const Output o = g.Step();
        if (std::count(o.events.begin(), o.events.end(), Event::respawned) != 0) by = o.by;
    }
    CHECK(by == 0);  // at the entrance: beside nobody, so the line names nobody
    CHECK(g.beside_asks == 1);
    CHECK(g.entrance_asks == 1);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::respawned));
    CHECK(g.life == CoopDbno::kRespawnLife);
}

TEST_CASE("dbno spectate: no move at all: up where he lay only with no enemy near him, else wait and try again") {
    Game g;
    g.team = {Mate(2, {30, 0, 0})};
    g.beside_result = CoopDbno::Moved::failed;
    g.entrance_result = CoopDbno::Moved::failed;
    g.enemy_near_us = true;
    Spectate(g);
    g.Run(CoopDbno::kSpectateMinUs + 3 * kFrame);
    CHECK(g.machine.Now() == State::spectating);
    CHECK(g.life == CoopDbno::kDownedLife);
    // Quiet again (kQuietUs): asked again.
    g.Run(CoopDbno::kQuietUs + kFrame);
    CHECK(g.beside_asks == 2);
    g.enemy_near_us = false;
    g.Run(CoopDbno::kQuietUs + 3 * kFrame);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::respawned));
}

TEST_CASE("dbno spectate: a move that never answers counts as failed after kRespawnWaitUs") {
    Game g;
    g.team = {Mate(2, {30, 0, 0})};
    g.beside_result = CoopDbno::Moved::none;  // no answer ever
    Spectate(g);
    g.Run(CoopDbno::kSpectateMinUs + kFrame);
    CHECK(g.beside_asks == 1);
    CHECK(g.Run(CoopDbno::kRespawnWaitUs - 2 * kFrame).state == State::spectating);
    CHECK(g.entrance_asks == 0);
    g.Run(2 * kFrame);
    CHECK(g.entrance_asks == 1);
    g.Step();
    CHECK(g.machine.Now() == State::up);
}

TEST_CASE("dbno: the last one up loading (a door, a teleport) is still up for the wipe while connected") {
    Game g;
    g.team = {Mate(2, {30, 0, 0}), Threatened(Mate(3, {31, 0, 0}), CoopDbno::Threat::enemy)};
    g.rules.bleed_s = 120;  // the wipe, not the bleed-out
    g.Down();
    g.team[0].state = State::downed;
    g.team[1].in_game = false;  // 3 takes a door
    g.team[1].loading = true;
    CHECK(g.Run(40 * kS).state == State::downed);  // a slow first load: as long as it takes
    CHECK_FALSE(g.Saw(Event::wiped));
    // They leave the session (a crash, a quit): nobody up, the wipe.
    g.team.pop_back();
    CHECK(g.Run(CoopDbno::kWipeGraceUs + kFrame).state == State::out);
    CHECK(g.Saw(Event::wiped));
}

TEST_CASE("dbno: one up who never had a Link (still on the title) is nobody up") {
    Game g;
    Teammate title = Mate(2);
    title.in_game = false;
    g.team = {Mate(3)};
    g.Down();
    g.team = {title};
    CHECK(g.Run(CoopDbno::kWipeGraceUs + kFrame).state == State::out);
    CHECK(g.Saw(Event::wiped));
}

TEST_CASE("dbno: the last one standing saved by a fairy is never out") {
    Game g;
    g.team = {Mate(2, {5, 0, 0}, State::spectating)};
    g.life = 0;
    CHECK(g.Run(2 * kS).state == State::up);  // the fairy's revive reads 0 for a while
    g.life = 20;
    CHECK(g.Run(CoopDbno::kDyingUs).state == State::up);
    CHECK(g.sent.empty());
    CHECK_FALSE(g.Saw(Event::died));
    // At no life past kDyingUs with a Link (no Game Over screen seen): out after all.
    g.life = 0;
    g.Run(CoopDbno::kDyingUs + kFrame);
    CHECK(g.machine.Now() == State::out);
}

TEST_CASE("dbno row 350: a life of 0, then no life to read (the bottle fairy's revive event): never died") {
    Game g;
    g.bottled_fairy = true;
    g.Step();
    g.life = 0;   // the game's own death: one read at 0
    g.Step();
    g.life.reset();  // its fairy's revive is an event: no life to read, for longer than kDyingUs
    g.bottled_fairy = false;
    CHECK(g.Run(CoopDbno::kDyingUs + 2 * kS).state == State::up);
    CHECK_FALSE(g.Saw(Event::died));
    g.life = 32;  // revived
    CHECK(g.Run(CoopDbno::kDyingUs + kS).state == State::up);
    CHECK_FALSE(g.Saw(Event::died));
    CHECK(g.sent.empty());
    CHECK_FALSE(g.life == 0);  // nothing of ours took it again
}

TEST_CASE("dbno row 350: no life read past kDyingUs after a 0 counts only as a read at 0, or the Game Over") {
    Game g;
    g.life = 0;
    g.Step();
    g.life.reset();
    g.Run(CoopDbno::kDyingUs + kS);
    CHECK(g.machine.Now() == State::up);
    g.life = 0;  // read again, still 0, past kDyingUs since the first: the game's death after all
    g.Step();
    CHECK(g.machine.Now() == State::out);
    CHECK(g.Saw(Event::died));
}

TEST_CASE("dbno row 350: the bottle fairy's revive (no life shorter than kGoneDeadUs) is never out") {
    static_assert(CoopDbno::kGoneDeadUs > 6'030'000);  // the measured revive: life 0 to full in 6.03 s
    Game g;
    g.team = {Mate(2, {5, 0, 0}, State::spectating)};  // the last one standing: the guard is off
    g.life = 0;
    g.Step();
    g.life.reset();  // the fairy's revive event: no life to read
    CHECK(g.Run(CoopDbno::kGoneDeadUs - kS).state == State::up);
    g.life = 32;  // revived
    CHECK(g.Run(CoopDbno::kGoneDeadUs + kS).state == State::up);
    CHECK_FALSE(g.Saw(Event::died));
    CHECK(g.sent.empty());
}

TEST_CASE("dbno row 350: a Link gone past kGoneDeadUs after a 0, no Game Over save: out (every game)") {
    Game g;
    g.team = {Mate(2, {5, 0, 0}, State::spectating)};
    g.life = 0;
    g.Step();
    g.life.reset();  // the Game Over screen, never pressed (or a Game Over with no save call)
    CHECK(g.Run(CoopDbno::kGoneDeadUs - kS).state == State::up);
    CHECK_FALSE(g.Saw(Event::died));
    g.Run(2 * kS);
    CHECK(g.machine.Now() == State::out);
    CHECK(g.Saw(Event::died));
    CHECK(g.sent.back().state == State::out);  // the others wipe without his button press
}

TEST_CASE("dbno row 350: the Game Over save after a 0 is out at once, before kGoneDeadUs") {
    Game g;
    g.team = {Mate(2, {5, 0, 0}, State::spectating)};
    g.life = 0;
    g.Step();
    g.life.reset();
    CHECK(g.Run(kS).state == State::up);
    g.game_over = true;  // Try Again / Quit Game saved the last state (patch 0024)
    CHECK(g.Step().state == State::out);
    CHECK(g.Saw(Event::died));
}

TEST_CASE("dbno row 350: a Game Over with no 0 read first (up, alive) is not ours to call") {
    Game g;
    g.Run(kS);
    g.game_over = true;
    CHECK(g.Step().state == State::up);
    CHECK_FALSE(g.Saw(Event::died));
}

// --- Rows 318 + 334: downed and spectating only with a teammate nearby ---

TEST_CASE("dbno row 334: a lethal hit with nobody nearby: no downed wait, the entrance at once, then up") {
    Game g;
    g.team = {Mate(1, {1, 0, 0}, State::up, "spot01")};  // up, but in another scene
    CHECK(g.Step().guard == Guard::last_stand);          // still held back: the respawn, not a Game Over
    const Output hit = g.Down();
    CHECK(hit.state == State::spectating);
    CHECK(hit.guard == Guard::shielded);
    CHECK(hit.move_entrance);
    CHECK(g.Saw(Event::alone));
    CHECK_FALSE(g.Saw(Event::went_down));
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(o.by == 0);
    CHECK(g.Saw(Event::respawned));
    CHECK_FALSE(g.Saw(Event::bled_out));
    CHECK(g.entrance_asks == 1);
    CHECK(g.beside_asks == 0);
    CHECK(g.life == CoopDbno::kRespawnLife);
    CHECK(o.guard == Guard::shielded);  // the mercy after coming back
    REQUIRE(g.sent.size() == 2);
    CHECK(g.sent[0].state == State::spectating);
    CHECK(g.sent[1] == proto::DbnoStatus{});
    CHECK(CoopDbno::OwnLine(Event::respawned, "") == "No teammate is near: you are back at the entrance");
    CHECK_FALSE(CoopDbno::OwnLine(Event::alone, ""));
}

TEST_CASE("dbno row 334: nearby is the game showing them (here): not here, no position or a bad one: alone") {
    for (int i = 0; i < 3; ++i) {
        Game g;
        g.team = {Mate(1)};
        if (i == 0) {
            g.auto_here = false;  // our scene, but another dungeon room (CheckMove not ok)
            g.team[0].here = false;
        } else if (i == 1) {
            g.team[0].position.reset();
        } else {
            g.team[0].position = Vec3{std::nanf(""), 0, 0};
        }
        CHECK(g.Down().state == State::spectating);
        CHECK(g.Saw(Event::alone));
    }
}

TEST_CASE("dbno row 334: a teammate taking a door at that frame still counts (kNearbyGraceUs, the load)") {
    {
        Game g;
        g.team = {Mate(1)};
        g.Step();
        g.team[0].in_game = false;  // a door: their scene loads
        g.team[0].loading = true;
        g.Run(5 * kS);  // however long the load takes
        CHECK(g.Down().state == State::downed);
        CHECK(g.Saw(Event::went_down));
        CHECK_FALSE(g.Saw(Event::alone));
    }
    {
        Game g;
        g.team = {Mate(1)};
        g.Step();
        g.team[0].scene = "spot01";  // gone through, now elsewhere
        g.Run(CoopDbno::kNearbyGraceUs - 2 * kFrame);
        CHECK(g.Down().state == State::downed);  // a moment ago: still nearby
    }
    {
        Game g;
        g.team = {Mate(1)};
        g.Step();
        g.team[0].scene = "spot01";
        g.Run(CoopDbno::kNearbyGraceUs);
        CHECK(g.Down().state == State::spectating);  // past the grace: alone
        CHECK(g.Saw(Event::alone));
    }
    {
        Game g;
        g.team = {Mate(1, {1, 0, 0}, State::up, "spot01")};
        g.Step();
        g.team[0].in_game = false;  // a load that did not start beside us
        g.team[0].loading = true;
        CHECK(g.Down().state == State::spectating);
    }
}

TEST_CASE("dbno row 334: three or more: any one nearby who is up is enough") {
    {
        Game g;
        g.team = {Mate(2, {1, 0, 0}, State::up, "spot01"), Mate(3, {30, 0, 0})};
        CHECK(g.Down().state == State::downed);
    }
    {
        Game g;
        g.team = {Mate(2, {1, 0, 0}, State::up, "spot01"), Mate(3, {1, 0, 0}, State::downed)};
        CHECK(g.Down().state == State::spectating);  // the one nearby is down: cannot revive
        CHECK(g.Saw(Event::alone));
    }
    {
        Game g;
        g.team = {Mate(2, {1, 0, 0}, State::up, "spot01"), Mate(3, {1, 0, 0}, State::spectating)};
        CHECK(g.Down().state == State::spectating);
        CHECK(g.Saw(Event::alone));
    }
}

TEST_CASE("dbno rows 318 + 334: downed, the one nearby takes a door: still downed through the load") {
    Game g;
    g.team = {Mate(2)};
    CHECK(g.Down().state == State::downed);
    g.team[0].in_game = false;
    g.team[0].loading = true;
    CHECK(g.Run(5 * kS).state == State::downed);
    g.team[0].in_game = true;  // back in our scene after the load: still nearby
    g.team[0].loading = false;
    CHECK(g.Run(3 * kS).state == State::downed);
    CHECK_FALSE(g.Saw(Event::alone));
    // Our own load (no Link to read, the glue sees nobody here): nobody judged gone meanwhile.
    g.life.reset();
    g.auto_here = false;
    g.team[0].here = false;
    CHECK(g.Run(5 * kS).state == State::downed);
    g.life = CoopDbno::kDownedLife;
    g.auto_here = true;
    CHECK(g.Run(kS).state == State::downed);
    CHECK_FALSE(g.Saw(Event::alone));
    // A revive goes on as before.
    CHECK(g.RunHeld(g.rules.ReviveUs() + kS, 2).state == State::up);
    CHECK(g.Saw(Event::revived));
}

TEST_CASE("dbno row 334: everyone else down: the downed path and its wipe, unchanged") {
    Game g;
    g.team = {Mate(2, {1, 0, 0}, State::downed)};
    CHECK(g.Down().state == State::downed);
    CHECK_FALSE(g.Saw(Event::alone));
    CHECK(g.Run(CoopDbno::kWipeGraceUs + kFrame).state == State::out);
    CHECK(g.Saw(Event::wiped));
    CHECK(g.entrance_asks == 0);
}

TEST_CASE("dbno row 334: solo or the mode off: nothing new") {
    Game g;
    g.connected = false;  // solo
    g.team.clear();
    CHECK(g.Step().guard == Guard::off);
    CHECK(g.Step(true).state == State::up);
    g.connected = true;
    g.team = {Mate(1, {1, 0, 0}, State::up, "spot01")};
    g.rules.on = false;
    CHECK(g.Step(true).state == State::up);
    CHECK(g.events.empty());
    CHECK(g.entrance_asks == 0);
}

TEST_CASE("dbno rows 318 + 334: downed, the last one nearby leaves: the entrance once kNearbyGraceUs is past") {
    Game g;
    g.rules.bleed_s = 10;
    g.team = {Threatened(Mate(2), CoopDbno::Threat::enemy), Mate(3, {1, 0, 0}, State::up, "spot01")};
    CHECK(g.Down().state == State::downed);
    g.team[0].scene = "spot01";  // they leave while we are down (3 is up, far)
    CHECK(g.Run(CoopDbno::kNearbyGraceUs).state == State::downed);
    CHECK(g.entrance_asks == 0);
    const Output asked = g.Step();
    CHECK(asked.state == State::spectating);
    CHECK(asked.move_entrance);
    CHECK(asked.left_us == 0);
    g.Step();
    CHECK(g.machine.Now() == State::up);  // long before the 10 s clock ran out
    CHECK(g.Saw(Event::alone));
    CHECK(g.Saw(Event::respawned));
    CHECK_FALSE(g.Saw(Event::bled_out));
    CHECK(g.entrance_asks == 1);
    CHECK(g.beside_asks == 0);
    CHECK(g.life == CoopDbno::kRespawnLife);
}

TEST_CASE("dbno row 318: the one watched leaves (a door, a warp): watched through the load, then the entrance") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.Step().watching == 2);
    g.team[0].in_game = false;  // a door
    g.team[0].loading = true;
    CHECK(g.Run(5 * kS).watching == 2);
    CHECK(g.entrance_asks == 0);
    g.team[0].in_game = true;  // through, in another scene
    g.team[0].loading = false;
    g.team[0].scene = "spot01";
    const Output still = g.Run(CoopDbno::kNearbyGraceUs);
    CHECK(still.state == State::spectating);
    CHECK(g.entrance_asks == 0);
    g.events.clear();
    const Output asked = g.Step();
    CHECK(asked.move_entrance);
    CHECK(asked.watching == 0);
    CHECK(g.Saw(Event::alone));
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(o.by == 0);
    CHECK(g.Saw(Event::respawned));
    CHECK(g.beside_asks == 0);
}

TEST_CASE("dbno row 318: three or more: only a nearby one is watched, the far one never") {
    Game g;
    g.position = {0, 0, 0};
    g.team = {Threatened(Mate(2, {1, 0, 0}, State::up, "spot01"), CoopDbno::Threat::enemy),
              Threatened(Mate(4, {20, 0, 0}), CoopDbno::Threat::enemy)};
    Spectate(g);
    CHECK(g.Step().watching == 4);
    CHECK_FALSE(g.Saw(Event::alone));
    // The nearby one goes down; the far one is still up: the entrance.
    g.team[1].state = State::downed;
    g.events.clear();
    const Output asked = g.Step();
    CHECK(asked.move_entrance);
    CHECK(g.Saw(Event::alone));
}

TEST_CASE("dbno row 318: the entrance refused with an enemy near us: tried again after kQuietUs, never every frame") {
    Game g;
    g.team = {Mate(2, {1, 0, 0}, State::up, "spot01")};
    g.entrance_result = CoopDbno::Moved::failed;
    g.enemy_near_us = true;
    CHECK(g.Down().state == State::spectating);
    CHECK(g.entrance_asks == 1);
    g.Run(CoopDbno::kQuietUs - 2 * kFrame);
    CHECK(g.entrance_asks == 1);
    CHECK(g.machine.Now() == State::spectating);
    CHECK(g.life == CoopDbno::kDownedLife);
    g.Run(3 * kFrame);
    CHECK(g.entrance_asks == 2);
    g.enemy_near_us = false;
    g.Run(3 * kFrame);
    CHECK(g.machine.Now() == State::up);  // refused again, nothing near: up where he lay
    CHECK(g.Saw(Event::respawned));
}

TEST_CASE("dbno row 330: downed, A held kGiveUpUs: the co-op death at once, then back beside the teammate") {
    Game g;
    CHECK(g.Down().state == State::downed);
    Output o = g.Step();
    CHECK(o.can_give_up);
    CHECK(o.give_up == 0.0f);
    g.give_up = true;
    o = g.Run(CoopDbno::kGiveUpUs / 2);
    CHECK(o.state == State::downed);
    CHECK(o.give_up > 0.4f);
    CHECK(o.give_up < 0.6f);
    o = g.Run(CoopDbno::kGiveUpUs / 2 + kFrame);
    CHECK(o.state == State::spectating);
    CHECK(g.Saw(Event::gave_up));
    CHECK_FALSE(g.Saw(Event::bled_out));
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK(o.watching == 1);
    CHECK(o.why == CoopDbno::Why::gave_up);
    CHECK(o.back == CoopDbno::Back::quiet);
    CHECK(g.life == CoopDbno::kDownedLife);  // never the game's death: no Game Over, no last save
    CHECK(g.sent.back().state == State::spectating);
    g.give_up = false;
    // No enemy near the one watched: beside them, then up (no entrance, no Try Again).
    o = g.Run(CoopDbno::kSpectateMinUs + CoopDbno::kQuietUs + 4 * kFrame);
    CHECK(g.beside_asks == 1);
    CHECK(g.entrance_asks == 0);
    CHECK(g.machine.Now() == State::up);
    CHECK(g.Saw(Event::respawned));
}

TEST_CASE("dbno row 330: A held as he went down counts only once let go, a short hold does nothing") {
    Game g;
    g.give_up = true;  // mashing A in the fight
    g.Down();
    CHECK(g.Run(CoopDbno::kGiveUpUs + kS).state == State::downed);
    CHECK_FALSE(g.Saw(Event::gave_up));
    g.give_up = false;
    g.Step();
    g.give_up = true;
    g.Run(CoopDbno::kGiveUpUs / 2);
    g.give_up = false;  // let go early: the hold starts over
    CHECK(g.Step().give_up == 0.0f);
    g.give_up = true;
    CHECK(g.Run(CoopDbno::kGiveUpUs - 2 * kFrame).state == State::downed);
    CHECK(g.Run(3 * kFrame).state == State::spectating);
    CHECK(g.Saw(Event::gave_up));
}

TEST_CASE("dbno row 330: no give up while a teammate revives us: the revive wins") {
    Game g;
    g.Down();
    g.Step();
    g.give_up = true;
    const Output o = g.RunHeld(g.rules.ReviveUs() + kS);
    CHECK_FALSE(g.Saw(Event::gave_up));
    CHECK_FALSE(o.can_give_up);
    CHECK(g.Saw(Event::revived));
}

TEST_CASE("dbno row 330: nobody else up (solo-like): no give up, the wipe and its Game Over unchanged") {
    Game g;
    g.team = {Mate(2, {1, 0, 0}, State::downed)};
    g.Down();
    g.Step();
    g.give_up = true;
    const Output o = g.Step();
    CHECK_FALSE(o.can_give_up);
    CHECK(g.Run(CoopDbno::kWipeGraceUs + kFrame).state == State::out);
    CHECK(g.Saw(Event::wiped));
    CHECK_FALSE(g.Saw(Event::gave_up));
    // Back from that Game Over: nobody to go to, nothing moved.
    g.life.reset();
    g.Run(kS);
    g.life = 12;
    g.team = {Mate(2)};
    CHECK(g.Step().state == State::up);
    CHECK(g.beside_asks == 0);
}

TEST_CASE("dbno row 330: the game's own death while a teammate stands: back from its Try Again, beside them") {
    Game g;
    g.team = {Mate(1, {1, 0, 0}), Mate(3, {9, 0, 0}, State::up, "spot01")};
    g.Down();
    g.life = 0;  // a script took the life anyway
    CHECK(g.Step().state == State::out);
    CHECK(g.Saw(Event::died));
    g.life.reset();  // its Game Over, then Try Again: the last save, far away
    g.Run(2 * kS);
    g.scene = "spot20";
    g.life = 12;
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(g.Saw(Event::back));
    CHECK(g.beside_asks == 1);
    CHECK(o.move_beside == 1);  // nobody in our scene now: the lowest number up
    CHECK(o.by == 1);
}

TEST_CASE("dbno row 330: its own lines") {
    CHECK(CoopDbno::OwnLine(Event::gave_up, "Mido")->find("you watch Mido") != std::string::npos);
    CHECK(CoopDbno::OwnLine(Event::gave_up, "") == "You gave up");
    CHECK(CoopDbno::OwnLine(Event::back, "Mido") == "You are back: you go to Mido");
    CHECK_FALSE(CoopDbno::OwnLine(Event::back, ""));
}

// --- design-interactions-smooth P4: the reviver's ring ---

TEST_CASE("dbno P4 ring: fills from the press, before any DBNO_STATE names us") {
    CoopDbno::ReviveRing ring;
    const std::uint64_t hold = On().ReviveUs();  // 5 s
    std::uint64_t t = 10 * kS;
    CHECK(ring.Frame(t, 2, true, hold, 0.0f, 1) == doctest::Approx(0.0f));
    for (int i = 0; i < 6; ++i) {  // 0.3 s: the old ring (DBNO_STATE only) still showed 0 here
        t += kFrame;
        ring.Frame(t, 2, true, hold, 0.0f, 1);
    }
    CHECK(ring.Frame(t += kFrame, 2, true, hold, 0.0f, 1) == doctest::Approx(0.35f / 5.0f).epsilon(0.01));
}

TEST_CASE("dbno P4 ring: a larger downed value is taken, a smaller one within 0.15 is kept") {
    CoopDbno::ReviveRing ring;
    const std::uint64_t hold = On().ReviveUs();
    std::uint64_t t = kS;
    ring.Frame(t, 2, true, hold, 0.0f, 1);
    t += kFrame;
    CHECK(ring.Frame(t, 2, true, hold, 0.4f, 2) == doctest::Approx(0.4f));  // larger: taken
    t += kFrame;
    CHECK(ring.Frame(t, 2, true, hold, 0.35f, 3) == doctest::Approx(0.4f));  // smaller by 0.05: kept
    t += kFrame;
    CHECK(ring.Frame(t, 2, true, hold, 0.35f, 3) == doctest::Approx(0.4f + 0.05f / 5.0f).epsilon(0.001));  // counts on
}

TEST_CASE("dbno P4 ring: never past the downed value by more than 0.15, a refused hold eases to it in 0.2 s") {
    CoopDbno::ReviveRing ring;
    const std::uint64_t hold = On().ReviveUs();
    std::uint64_t t = kS;
    ring.Frame(t, 2, true, hold, 0.1f, 1);
    float most = 0.0f;
    for (int i = 0; i < 100; ++i) {  // 5 s held, the downed game never counts us (no new DBNO_STATE)
        t += kFrame;
        most = std::max(most, ring.Frame(t, 2, true, hold, 0.1f, 1));
    }
    CHECK(most <= 0.1f + CoopDbno::kRingLeadMax + 1e-5f);
    // It names another reviver: its value for us is 0 -> eased there in 0.2 s, not snapped.
    t += kFrame;
    const float first = ring.Frame(t, 2, true, hold, 0.0f, 2);
    CHECK(first > 0.2f);
    t += 2 * CoopDbno::kRingEaseUs / 4;
    const float mid = ring.Frame(t, 2, true, hold, 0.0f, 2);
    CHECK(mid < first);
    CHECK(mid > 0.0f);
    t += CoopDbno::kRingEaseUs;
    CHECK(ring.Frame(t, 2, true, hold, 0.0f, 2) == doctest::Approx(0.0f));
    for (int i = 0; i < 20; ++i) {  // refused: the downed value only, no own count creeping back
        t += kFrame;
        CHECK(ring.Frame(t, 2, true, hold, 0.0f, 2) == doctest::Approx(0.0f));
    }
    // It counts us again: taken, then our own count runs on.
    t += kFrame;
    CHECK(ring.Frame(t, 2, true, hold, 0.02f, 3) == doctest::Approx(0.02f));
    t += kFrame;
    CHECK(ring.Frame(t, 2, true, hold, 0.02f, 3) > 0.02f);
}

TEST_CASE("dbno P4 ring: let go or another target shows the downed value, a new hold counts afresh") {
    CoopDbno::ReviveRing ring;
    const std::uint64_t hold = On().ReviveUs();
    std::uint64_t t = kS;
    ring.Frame(t, 2, true, hold, 0.0f, 1);
    for (int i = 0; i < 10; ++i) {
        ring.Frame(t += kFrame, 2, true, hold, 0.0f, 1);
    }
    CHECK(ring.Frame(t += kFrame, 2, false, hold, 0.05f, 1) == doctest::Approx(0.05f));  // let go
    CHECK(ring.Frame(t += kFrame, 2, true, hold, 0.05f, 1) == doctest::Approx(0.05f));   // pressed again: from there
    CHECK(ring.Frame(t += kFrame, 3, true, hold, 0.0f, 4) == doctest::Approx(0.0f));     // another downed player
    CHECK(ring.Frame(t += kFrame, 3, true, 0, 0.0f, 4) == doctest::Approx(0.0f));        // no hold time: told only
}

TEST_CASE("dbno: a Villain teammate is never up: no last stand, nobody to watch or come up beside") {
    // Lane 2, 2026-12-11: a Hero downed next to a Villain's spirit respawned beside it.
    {
        Game g;
        g.rules.bleed_s = 10;
        Teammate v = Mate(2);
        v.villain = true;
        g.team = {v};
        CHECK(g.Step().guard == Guard::off);  // alone with a Villain: the game's own rules
        g.Down();
        const Output o = g.Run(CoopDbno::kWipeGraceUs + kFrame);
        CHECK(o.state == State::out);  // the Game Over, as with nobody else
        CHECK(g.Saw(Event::wiped));
        CHECK(g.beside_asks == 0);
    }
    {
        Game g;
        g.rules.bleed_s = 10;
        Teammate v = Mate(2, {1, 0, 0});
        v.villain = true;
        g.team = {v, Mate(3, {20, 0, 0})};
        g.Down();
        const Output o = g.Run(10 * kS + kFrame);
        CHECK(o.state == State::spectating);
        CHECK(o.watching == 3);  // the Hero, not the nearer Villain
    }
}

TEST_CASE("dbno: a downed player turned Villain gets up") {
    Game g;
    g.Down();
    g.villain = true;
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(g.life == 12);
    CHECK(g.sent.back() == proto::DbnoStatus{});
}

// Issue 423: Heroes vs Villains. A Villain (a spirit, a possessed enemy) never counts as up for down but not out.
Teammate VillainMate(std::uint8_t number, const Vec3& at = {1, 0, 0}, std::string scene = "spot00") {
    Teammate t = Mate(number, at, State::up, std::move(scene));
    t.villain = true;
    return t;
}

TEST_CASE("dbno hv: a Villain up is not up (issue 423)") {
    CHECK(CoopDbno::Standing(Mate(2)));
    CHECK_FALSE(CoopDbno::Standing(VillainMate(2)));
    CHECK_FALSE(CoopDbno::Standing(Mate(2, {1, 0, 0}, State::downed)));
}

TEST_CASE("dbno hv: with only a Villain up a Hero gets the lone player's Game Over, never beside the spirit (issue 423)") {
    Game g;
    g.team = {VillainMate(2, {5, 0, 0})};
    CHECK(g.Step().guard == Guard::off);  // nobody up: the game's own rules, as alone
    // A downed Hero (the Villain went up meanwhile): nobody to wait for, the wipe, never spectating the Villain.
    Game d;
    d.rules.bleed_s = 10;
    d.team = {Mate(2, {5, 0, 0})};
    d.Down();
    REQUIRE(d.machine.Now() == State::downed);
    d.team = {VillainMate(2, {5, 0, 0})};
    const Output o = d.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK(o.state == State::out);
    CHECK(d.Saw(Event::wiped));
    CHECK_FALSE(d.Saw(Event::bled_out));
    CHECK(o.watching == 0);
    CHECK(d.beside_asks == 0);
    CHECK_FALSE(o.can_give_up);
}

TEST_CASE("dbno hv: a Villain spirit beside a Hero changes nothing: watch and come up beside the Hero (issue 423)") {
    Game g;
    g.team = {VillainMate(2, {3, 0, 0}), Mate(3, {30, 0, 0})};
    Spectate(g);  // bled out with Hero 3 up
    CHECK(g.Step().watching == 3);
    std::uint8_t beside = 0;
    for (int i = 0; i < 60 * 30 && beside == 0; ++i) {
        beside = g.Step().move_beside;
    }
    CHECK(beside == 3);
    const Output up = g.Step();
    CHECK(up.state == State::up);
    CHECK(up.by == 3);
}

TEST_CASE("dbno hv: a Villain nearby keeps nobody downed: a Hero far away means the entrance at once (issue 423)") {
    Game g;
    g.team = {VillainMate(2, {1, 0, 0}), Mate(3, {900, 0, 0}, State::up, "spot01")};
    g.Step();
    g.Down();
    CHECK(g.Saw(Event::alone));
    CHECK(g.entrance_asks == 1);
    CHECK(g.beside_asks == 0);
}

TEST_CASE("dbno hv: a Villain holding the revive button revives nobody, a Hero beside does (issue 423)") {
    Game g;
    g.team = {VillainMate(2, {1, 0, 0}), Mate(3, {1, 0, 0})};
    g.Down();
    CHECK(g.RunHeld(kS, 2).reviver == 0);
    CHECK(g.machine.Now() == State::downed);
    CHECK(g.RunHeld(kS, 3).reviver == 3);
}

// --- design-dbno-boss-revive-grow-0142: the hold grows with each down in a boss fight ---

TEST_CASE("dbno boss grow: the hold, 25% more per earlier down, whole tenths, capped at 3x and 10 s") {
    Rules r = On();  // 5 s, 25%
    CHECK(r.HoldTenths(0) == 50);
    CHECK(r.HoldTenths(1) == 63);   // 62.5 rounded
    CHECK(r.HoldTenths(2) == 75);
    CHECK(r.HoldTenths(3) == 88);
    CHECK(r.HoldTenths(4) == 100);  // the 5th down: 10 s
    CHECK(r.HoldTenths(9) == 100);  // never past kDbnoMaxReviveTenths
    CHECK(r.HoldTenths(255) == 100);
    r.revive_tenths = 20;
    CHECK(r.HoldTenths(10) == 60);  // 3 x the rules' hold
    r.revive_tenths = proto::kDbnoMinReviveTenths;
    CHECK(r.HoldTenths(0) == proto::kDbnoMinReviveTenths);
    r.boss_grow = 0;                // the host's row off
    r.revive_tenths = 50;
    CHECK(r.HoldTenths(7) == 50);
    r.boss_grow = proto::kDbnoMaxBossGrow;
    CHECK(r.HoldTenths(1) == 100);
}

namespace {
// Down in the fight, then held by player 1 until up; returns the hold told and how long it took.
std::pair<std::uint8_t, std::uint64_t> DownAndRevive(Game& g) {
    g.sent.clear();
    g.Down();
    REQUIRE(!g.sent.empty());
    const std::uint8_t told = g.sent.back().hold_tenths;
    const std::uint64_t from = g.now;
    for (int i = 0; i < 400 && g.machine.Now() == State::downed; ++i) {
        g.machine.Hold(1, true, g.now);
        g.Step();
    }
    REQUIRE(g.machine.Now() == State::up);
    g.Run(3 * kS);  // past the mercy shield
    return {told, g.now - 3 * kS - from};
}
}  // namespace

TEST_CASE("dbno boss grow: the 1st, 2nd and 5th down in a boss fight, the revive counted to the told hold") {
    Game g;
    g.boss_fight = true;
    auto [t1, us1] = DownAndRevive(g);
    CHECK(t1 == 50);
    CHECK(us1 >= 5 * kS);
    CHECK(us1 <= 5 * kS + 2 * kFrame);
    auto [t2, us2] = DownAndRevive(g);
    CHECK(t2 == 63);
    CHECK(us2 >= 6'300'000);
    CHECK(us2 <= 6'300'000 + 2 * kFrame);
    DownAndRevive(g);
    DownAndRevive(g);
    auto [t5, us5] = DownAndRevive(g);
    CHECK(t5 == 100);
    CHECK(us5 >= 10 * kS);
    // Every status sent is one the codec takes (hold_tenths within the limits).
    g.Down();
    for (const auto& s : g.sent) {
        std::vector<std::uint8_t> bytes;
        CHECK(proto::encode(proto::Message{s}, bytes) == proto::Error::none);
    }
}

TEST_CASE("dbno boss grow: the progress told and the revive moment follow the grown hold") {
    Game g;
    g.boss_fight = true;
    DownAndRevive(g);
    g.Down();
    const Output half = g.RunHeld(3'150'000);  // half of 6.3 s
    CHECK(half.state == State::downed);
    CHECK(half.progress == doctest::Approx(0.5f).epsilon(0.05));
    CHECK(g.sent.back().hold_tenths == 63);
    CHECK(g.sent.back().progress == doctest::Approx(127).epsilon(0.1));
}

TEST_CASE("dbno boss grow: no fight, or the host's row off: the rules' hold every time") {
    Game g;
    CHECK(DownAndRevive(g).first == 50);
    CHECK(DownAndRevive(g).first == 50);
    Game h;
    h.boss_fight = true;
    h.rules.boss_grow = 0;
    CHECK(DownAndRevive(h).first == 50);
    CHECK(DownAndRevive(h).first == 50);
}

TEST_CASE("dbno boss grow: the count is forgotten 10 s after the fight, kept through a shorter gap") {
    Game g;
    g.boss_fight = true;
    DownAndRevive(g);
    g.boss_fight = false;           // a moment out of the fight phase (a reload, the outro's end)
    g.Run(CoopDbno::kBossDownsKeepUs - kS);
    g.boss_fight = true;
    CHECK(DownAndRevive(g).first == 63);
    g.boss_fight = false;
    g.Run(CoopDbno::kBossDownsKeepUs + kFrame);
    g.boss_fight = true;
    CHECK(DownAndRevive(g).first == 50);
    // A down outside a fight is not counted and takes the rules' hold.
    g.boss_fight = false;
    CHECK(DownAndRevive(g).first == 50);
    g.boss_fight = true;
    CHECK(DownAndRevive(g).first == 63);
}

TEST_CASE("dbno boss grow: the host changes the rules mid-hold: the hold follows at the next frame") {
    Game g;
    g.boss_fight = true;
    DownAndRevive(g);
    g.Down();
    CHECK(g.sent.back().hold_tenths == 63);
    g.rules.boss_grow = 0;
    g.Run(kS);
    CHECK(g.sent.back().hold_tenths == 50);
}

TEST_CASE("dbno boss grow: the reviver's ring at the downed game's told 6.3 s hold fills in 6.3 s and never stalls") {
    // The downed game (g) counts and tells; the reviver's ring takes its DBNO_STATE (one frame late) and its hold.
    Game g;
    g.boss_fight = true;
    DownAndRevive(g);
    g.Down();
    CoopDbno::Roster roster;
    CoopDbno::ReviveRing ring;
    const Rules reviver_rules = On();  // the reviver's own rules: 5 s, which would run ahead and stall
    std::size_t seen = 0;
    float last = 0.0f;
    float at_half_second = 0.0f;
    std::uint64_t full_at = 0;
    const std::uint64_t start = g.now;
    for (int i = 0; i < 200 && g.machine.Now() == State::downed; ++i) {
        g.machine.Hold(1, true, g.now);
        g.Step();
        for (; seen < g.sent.size(); ++seen) {
            proto::DbnoStatus s = g.sent[seen];
            s.player_number = 2;
            roster.Set(s, g.now);
        }
        const auto e = roster.Downed(2);
        const std::uint64_t hold_us = CoopDbno::Roster::HoldUs(e, reviver_rules);
        const float told = e && e->status.reviver == 1 ? static_cast<float>(e->status.progress) / 255.0f : 0.0f;
        const float shown = ring.Frame(g.now, 2, true, hold_us, told, e ? e->at_us : 0);
        CHECK(shown >= last - 0.0001f);  // never goes back
        if ((g.now - start) % 500'000 < kFrame && g.now - start >= 500'000) {
            CHECK(shown > at_half_second);  // and never stands still for half a second
            at_half_second = shown;
        }
        last = shown;
        if (shown >= 0.999f && full_at == 0) full_at = g.now - start;
        if (e) CHECK(hold_us == 6'300'000);
    }
    CHECK(g.machine.Now() == State::up);
    CHECK(last >= 0.95f);
    CHECK(g.now - start >= 6'300'000);
    CHECK(g.now - start <= 6'300'000 + 2 * kFrame);
}

TEST_CASE("dbno boss grow: the ring's pace before any state of this down (no entry, or hold 0) is the rules'") {
    const Rules rules = On();
    CHECK(CoopDbno::Roster::HoldUs(std::nullopt, rules) == rules.ReviveUs());
    CoopDbno::Roster::Entry e;
    e.status = proto::DbnoStatus{2, State::downed, 300, 0, 0, 0};
    CHECK(CoopDbno::Roster::HoldUs(e, rules) == rules.ReviveUs());
    e.status.hold_tenths = 88;
    CHECK(CoopDbno::Roster::HoldUs(e, rules) == 8'800'000);
}

// ---- design-rogue-core P1c: down but not out in a Trial of Courage run ----

TEST_CASE("dbno run: the run's rules (solo: on, no bleed-out, a session: the host's values, on)") {
    Rules host;
    host.on = false;
    host.bleed_s = 30;
    host.revive_tenths = 40;
    host.revive_life = 8;
    const Rules solo = CoopDbno::RunRules(host, false);
    CHECK(solo.on);
    CHECK(solo.bleed_s == 0);
    CHECK(solo.revive_life == Rules{}.revive_life);
    const Rules session = CoopDbno::RunRules(host, true);
    CHECK(session.on);
    CHECK(session.bleed_s == 30);
    CHECK(session.revive_tenths == 40);
    CHECK(session.revive_life == 8);
}

TEST_CASE("dbno run: solo, one life: down, then nobody standing is the run's end, never the game's death") {
    Game g;
    g.connected = false;   // (no session)
    g.team.clear();
    g.rules = CoopDbno::RunRules(Rules{}, false);
    g.run.on = true;
    CHECK(g.Step().guard == Guard::last_stand);   // (one life also alone)
    Output out = g.Down();
    CHECK(out.state == State::downed);
    CHECK(g.Saw(Event::went_down));
    out = g.Step();   // (no bleed-out: watching nobody)
    CHECK(out.state == State::spectating);
    CHECK(out.guard == Guard::shielded);
    CHECK_FALSE(out.all_down);
    out = g.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK(out.all_down);
    CHECK(out.state == State::spectating);   // (not out: no Game Over)
    CHECK(out.guard == Guard::shielded);
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK(*g.life == CoopDbno::kDownedLife);
    CHECK(g.entrance_asks == 0);
    // The result: up again with the rules' hearts.
    g.run.revive_all = true;
    out = g.Step();
    CHECK(out.state == State::up);
    CHECK(*g.life == g.rules.revive_life);
    CHECK_FALSE(out.all_down);
}

TEST_CASE("dbno run: a bottled fairy revives by the game's own rule, solo and in a session (design-rogue-core P2)") {
    for (const bool session : {false, true}) {
        Game g;
        if (!session) {
            g.connected = false;
            g.team.clear();
        }
        g.rules = CoopDbno::RunRules(session ? On() : Rules{}, session);
        g.run.on = true;
        CHECK(g.Step().guard == Guard::last_stand);
        g.bottled_fairy = true;
        CHECK(g.Step().guard == Guard::off);   // the lethal hit is the game's: its death, its fairy
        g.life = 0;
        Output out = g.Run(3 * kS);
        CHECK(g.machine.Now() == State::up);   // never downed, nobody told
        CHECK_FALSE(out.all_down);
        g.bottled_fairy = false;               // the fairy left the bottle
        g.life = 32;
        out = g.Step();
        CHECK(out.state == State::up);
        CHECK(out.guard == Guard::last_stand);   // one life again: the next lethal hit downs
        CHECK_FALSE(out.all_down);
        CHECK(g.events.empty());
    }
}

// design-rogue-core-p2-rows-0145 phase C: a formed player's form death is Link's lethal loss (the forms' own
// OwesLethalLoss + GiveLethalLoss, enemy_forms_test), a plain lethal hit here: no form code in down but not out.
TEST_CASE("dbno run phase C: the form's death downs Link (session), ends the run (solo), a held fairy saves Link") {
    for (const bool session : {false, true}) {
        CAPTURE(session);
        Game g;
        if (!session) {
            g.connected = false;
            g.team.clear();
        }
        g.rules = CoopDbno::RunRules(session ? On() : Rules{}, session);
        g.run.on = true;
        CHECK(g.Step().guard == Guard::last_stand);
        Output out = g.Down();   // the form died: GiveLethalLoss, his whole life as one hit through the guard
        CHECK(out.state == State::downed);
        CHECK(g.Saw(Event::went_down));
        if (!session) {
            out = g.Run(CoopDbno::kWipeGraceUs + 2 * kFrame);
            CHECK(out.all_down);   // alone: the run's end, never the game's death
            CHECK(out.state == State::spectating);
        } else {
            CHECK(g.machine.Now() == State::downed);   // a teammate's revive, as any downed player
            CHECK_FALSE(out.all_down);
        }
    }
    // With a fairy in his bottle the guard is off: the loss is the game's death and its fairy brings Link back.
    for (const bool session : {false, true}) {
        CAPTURE(session);
        Game g;
        if (!session) {
            g.connected = false;
            g.team.clear();
        }
        g.rules = CoopDbno::RunRules(session ? On() : Rules{}, session);
        g.run.on = true;
        g.bottled_fairy = true;
        CHECK(g.Step().guard == Guard::off);
        g.life = 0;   // the form's lethal loss
        const Output out = g.Run(3 * kS);
        CHECK(g.machine.Now() == State::up);
        CHECK_FALSE(out.all_down);
        CHECK_FALSE(g.Saw(Event::went_down));
    }
}

TEST_CASE("dbno run: a picked fairy saves one fall, the second is the run's rule: solo the result, with a friend downed (design-rogue-core-p2-rows A)") {
    for (const bool session : {false, true}) {
        CAPTURE(session);
        Game g;
        if (!session) {
            g.connected = false;
            g.team.clear();
        }
        g.rules = CoopDbno::RunRules(session ? On() : Rules{}, session);
        g.run.on = true;
        g.bottled_fairy = true;   // (the Bottled Fairy pick: BottleItem = Fairy)
        CHECK(g.Step().guard == Guard::off);
        g.life = 0;               // fall 1: the game's own death, its fairy
        g.Step();
        g.life.reset();           // (the revive event: no life to read)
        g.bottled_fairy = false;  // (the fairy left the bottle)
        g.Run(2 * kS);
        g.life = 32;
        Output out = g.Run(CoopDbno::kDyingUs + kS);
        CHECK(out.state == State::up);
        CHECK(out.guard == Guard::last_stand);
        CHECK_FALSE(g.Saw(Event::died));
        CHECK_FALSE(g.Saw(Event::went_down));
        CHECK(g.sent.empty());
        // Fall 2: no fairy: downed by the run's guard, never the game's death.
        out = g.Down();
        CHECK(out.state == State::downed);
        CHECK(g.Saw(Event::went_down));
        CHECK_FALSE(g.Saw(Event::died));
        if (session) {
            CHECK_FALSE(g.sent.empty());   // (the friend is told: a revive hold, the bleed)
            CHECK_FALSE(g.Run(kS).all_down);
        } else {
            out = g.Run(CoopDbno::kWipeGraceUs + 2 * kFrame);
            CHECK(out.all_down);          // (solo: nobody standing is the run's result)
            CHECK(out.state == State::spectating);
        }
    }
}

TEST_CASE("dbno run: no run, no session: the game's own death as before") {
    Game g;
    g.connected = false;
    g.team.clear();
    CHECK(g.Step().guard == Guard::off);
    g.Down();
    CHECK(g.Step().state == State::up);
}

TEST_CASE("dbno run: a session's downed player with nobody near stays down (no entrance), the next wave brings a spectator up") {
    Game g;
    g.team = {Mate(1, {40, 0, 0})};   // (up, far: not in reach)
    g.auto_here = false;
    g.team[0].here = false;            // (not nearby: outside a run, row 334's entrance trip)
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    Output out = g.Down();
    CHECK(out.state == State::downed);
    CHECK(g.entrance_asks == 0);
    out = g.Run(g.rules.BleedUs() + kS);   // (bled out: spectating, waiting for the next wave)
    CHECK(out.state == State::spectating);
    CHECK(g.entrance_asks == 0);
    CHECK(g.beside_asks == 0);
    out = g.Run(10 * kS);   // (quiet: still spectating, a run comes back only at a wave's start)
    CHECK(out.state == State::spectating);
    CHECK(g.beside_asks == 0);
    g.run.wave_start = true;
    out = g.Step();
    CHECK(g.beside_asks == 1);
    out = g.Step();   // (the move done: up beside them, the rules' hearts)
    CHECK(out.state == State::up);
    CHECK(g.Saw(Event::respawned));
    CHECK(*g.life == std::min<std::int32_t>(g.rules.revive_life, 40));
}

TEST_CASE("dbno run: every player down in a session: all down, nobody out") {
    Game g;
    g.team = {Mate(1, {1, 0, 0}, State::downed)};
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    g.Down();
    const Output out = g.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK(out.all_down);
    CHECK(out.state == State::downed);
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK(*g.life == CoopDbno::kDownedLife);
}

// audit-trial-run-0144 F8: in a run only players in the arena (trial_me in_arena) count as up.
TEST_CASE("dbno run: a player outside the arena never keeps our fall from being all down") {
    Game g;
    Teammate away = Mate(1, {1, 0, 0}, State::up, "spot01");   // (up, on its way: another scene)
    away.out_of_run = true;
    g.team = {away};
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    Output out = g.Down();
    CHECK(out.state == State::downed);
    out = g.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK(out.all_down);                     // (before F8: never; the run had no end)
    CHECK_FALSE(g.Saw(Event::wiped));
    CHECK(g.entrance_asks == 0);
}

TEST_CASE("dbno run: the next wave brings a spectator up beside one in the arena, never one outside it") {
    Game g;
    Teammate away = Mate(1, {20, 0, 0});      // (the field arena is in Hyrule Field: same scene, nearer, outside its circle)
    away.out_of_run = true;
    away.here = false;
    Teammate in = Mate(2, {40, 0, 0});        // (in the arena, out of reach)
    in.here = false;
    g.auto_here = false;
    g.team = {away, in};
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    g.Down();
    Output out = g.Run(g.rules.BleedUs() + kS);
    CHECK(out.state == State::spectating);
    CHECK_FALSE(out.all_down);
    g.run.wave_start = true;
    out = g.Step();
    CHECK(out.move_beside == 2);
    CHECK(g.beside_asks == 1);
}

TEST_CASE("dbno run: a player in the arena stands (no all down), one outside it never counts as standing") {
    Game g;
    g.team = {Mate(1, {1, 0, 0})};   // (in the arena: out_of_run false)
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    g.Down();
    const Output out = g.Run(CoopDbno::kWipeGraceUs + kFrame);
    CHECK_FALSE(out.all_down);
    CHECK(CoopDbno::Standing(g.team[0]));
    Teammate away = g.team[0];
    away.out_of_run = true;
    CHECK_FALSE(CoopDbno::Standing(away));
}


// rca-trial-bystander-0144 fix 5.2: a game outside the run while one is on (its run file not in) keeps the story's rules.
TEST_CASE("dbno run: the run's rules only for a game that plays its run file") {
    CHECK(CoopDbno::RunRulesHere(true, true));
    CHECK_FALSE(CoopDbno::RunRulesHere(true, false));   // (an outsider: before fix 5.2 the run's rules, spectate and all)
    CHECK_FALSE(CoopDbno::RunRulesHere(false, true));
    CHECK_FALSE(CoopDbno::RunRulesHere(false, false));
}

// --- design-boss-owner-model-0144 P5: downed players spectate until the boss falls ---

TEST_CASE("dbno boss spectate: no enemy near the one watched mid-fight: still watching until the boss falls") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::clear)};
    g.boss_fight = true;
    g.boss_spectate = true;
    Spectate(g);
    // The boss away from them (quiet) for long: no move, no respawn while the fight runs.
    CHECK(g.Run(30 * kS).state == State::spectating);
    CHECK(g.beside_asks == 0);
    CHECK(g.entrance_asks == 0);
    CHECK_FALSE(g.Saw(Event::respawned));
    CHECK(std::count(g.events.begin(), g.events.end(), Event::boss_watch) == 1);
    CHECK(CoopDbno::OwnLine(Event::boss_watch, "Saria") ==
          "The boss fight goes on: you watch Saria until the boss falls");
    // The boss falls (its outro over): the quiet rule, then up beside them.
    g.boss_fight = false;
    g.boss_spectate = false;
    CHECK(g.Run(CoopDbno::kQuietUs - kFrame).state == State::spectating);
    g.Run(2 * kFrame);
    const Output o = g.Step();
    CHECK(o.state == State::up);
    CHECK(g.beside_asks == 1);
    CHECK(g.Saw(Event::respawned));
    CHECK(g.life == CoopDbno::kRespawnLife);
}

TEST_CASE("dbno boss spectate: the key off (boss_fight only): back up by the quiet rule as before") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::clear)};
    g.boss_fight = true;
    Spectate(g);
    CHECK(g.Run(CoopDbno::kQuietUs + 3 * kFrame).state == State::up);
    CHECK_FALSE(g.Saw(Event::boss_watch));
}

TEST_CASE("dbno boss spectate: nobody left up mid-fight: the wipe and the real Game Over, unchanged") {
    Game g;
    g.team = {Threatened(Mate(2, {30, 0, 0}), CoopDbno::Threat::enemy)};
    g.boss_fight = true;
    g.boss_spectate = true;
    Spectate(g);
    g.Run(5 * kS);
    g.team[0].state = State::out;  // the last one standing died the game's death
    CHECK(g.Run(CoopDbno::kWipeGraceUs - kFrame).state == State::spectating);
    const Output o = g.Step();
    CHECK(o.state == State::out);
    CHECK(g.Saw(Event::wiped));
    CHECK(g.life == 0);
}

TEST_CASE("dbno boss spectate: gave up mid-fight: watching until the boss falls too") {
    Game g;
    g.team = {Threatened(Mate(2, {1, 0, 0}), CoopDbno::Threat::clear)};
    g.boss_fight = true;
    g.boss_spectate = true;
    g.Down();
    g.Step();
    g.give_up = true;
    g.Run(CoopDbno::kGiveUpUs + 2 * kFrame);
    g.give_up = false;
    REQUIRE(g.machine.Now() == State::spectating);
    CHECK(g.Step().why == CoopDbno::Why::gave_up);
    CHECK(g.Step().back == CoopDbno::Back::boss);
    CHECK(g.Run(20 * kS).state == State::spectating);
    CHECK(g.Saw(Event::boss_watch));
    g.boss_fight = false;
    g.boss_spectate = false;
    CHECK(g.Run(CoopDbno::kQuietUs + 3 * kFrame).state == State::up);
}

TEST_CASE("rca-trial-guest-again-0144 T4: downed between the runs (Again's trip to the title): up at once, shielded") {
    Game g;
    g.rules = CoopDbno::RunRules(On(), true);
    g.run.on = true;
    Output out = g.Down();   // (the old arena's enemies, the run back in gather)
    CHECK(out.state == State::downed);
    g.run.revive_all = CoopRogue::TripSafe(CoopRogue::RunState::gather, CoopRogue::TripStep::again_to_title);
    out = g.Step();
    CHECK(out.state == State::up);
    CHECK(out.guard == Guard::shielded);
    CHECK(*g.life == g.rules.revive_life);
    // the new run's arena (no trip of ours): the run's rules again
    CHECK_FALSE(CoopRogue::TripSafe(CoopRogue::RunState::gather, CoopRogue::TripStep::none));
}

TEST_CASE("dbno: a split-screen seat's own number (past every session number) is a player the rules count") {
    // design-trial-seats-0145 S1: the Machine's per-player arrays and the roster take kMaxPlayers + 3.
    constexpr std::uint8_t seat = proto::kMaxPlayers + 3;
    static_assert(seat == CoopDbno::kMostNumber);
    Game g;
    g.team = {Mate(1, {50, 0, 0}), Mate(seat)};
    CHECK(CoopDbno::Standing(g.team[1]));
    g.Down();
    for (int i = 0; i < 120 && g.machine.Now() == State::downed; ++i) {
        g.machine.Hold(seat, true, g.now);
        g.Step();
    }
    CHECK(g.machine.Now() == State::up);
    CoopDbno::Roster roster;
    proto::DbnoStatus s;
    s.player_number = seat;
    s.state = State::downed;
    roster.Set(s, 1);
    CHECK(roster.StateOf(seat) == State::downed);
}

// --- fix-trial-bleed-out-in-pick-0153: the party's pick holds the world ---

TEST_CASE("dbno held: a pick takes nothing off the bleed-out, and it runs on after") {
    Game g;
    g.run.on = true;
    g.Down();
    const std::uint64_t before = g.Run(5 * kS).left_us;
    g.world_held = true;
    const Output held = g.Run(60 * kS);  // four picks in a row, longer than the whole bleed-out
    CHECK(held.state == State::downed);
    CHECK(held.left_us == before);
    CHECK_FALSE(g.Saw(Event::bled_out));
    g.world_held = false;
    CHECK(g.Run(10 * kS).left_us == before - 10 * kS);
    CHECK(g.Run(before).state == State::spectating);
    CHECK(g.Saw(Event::bled_out));
}

TEST_CASE("dbno held: a revive under way keeps its share and goes on after the pick") {
    Game g;
    g.run.on = true;
    g.Down();
    const auto hold = [&g](std::uint64_t us) {
        Output o;
        for (std::uint64_t t = 0; t < us; t += kFrame) {
            g.machine.Hold(1, true, g.now);
            o = g.Step();
        }
        return o;
    };
    const Output half = hold(2 * kS);
    REQUIRE(half.reviver == 1);
    // The pick page has the reviver's pad: no hold reaches us for the whole pick.
    g.world_held = true;
    const Output held = g.Run(15 * kS);
    CHECK(held.state == State::downed);
    CHECK(held.reviver == 1);
    CHECK(held.progress == half.progress);
    CHECK(held.left_us == half.left_us);
    // Nor does one held through the pick fill the ring while nothing moves.
    CHECK(hold(15 * kS).progress == half.progress);
    g.world_held = false;
    g.machine.Hold(1, false, g.now);  // let go for the pick, pressed again half a second after it
    g.world_held = true;
    g.Step();
    g.world_held = false;
    CHECK(g.Run(kS / 2).progress >= half.progress);
    CHECK(hold(kS).state == State::downed);
    CHECK(hold(2 * kS).state == State::up);
    CHECK(g.Saw(Event::revived));
}

TEST_CASE("dbno held: all down waits for the pick") {
    Game g;
    g.run.on = true;
    g.Down();
    g.team = {Mate(1, {1, 0, 0}, State::downed)};
    g.world_held = true;
    CHECK_FALSE(g.Run(15 * kS).all_down);
    g.world_held = false;
    CHECK(g.Run(CoopDbno::kWipeGraceUs + kS).all_down);
}

TEST_CASE("dbno held: the A that picks a card never gives up, not when held past the pick either") {
    Game g;
    g.run.on = true;
    g.Down();
    g.Run(kS);
    g.world_held = true;
    g.give_up = true;
    CHECK(g.Run(10 * kS).give_up == 0.0f);
    g.world_held = false;
    CHECK(g.Run(5 * kS).give_up == 0.0f);
    CHECK(g.machine.Now() == State::downed);
    g.give_up = false;
    g.Step();
    g.give_up = true;  // a fresh press counts as ever
    g.Run(CoopDbno::kGiveUpUs + kFrame);
    CHECK(g.Saw(Event::gave_up));
}

TEST_CASE("dbno held: the shield after a revive and a bottled fairy's time last over the pick") {
    Game g;
    g.run.on = true;
    g.Down();
    for (std::uint64_t t = 0; t < 6 * kS && g.machine.Now() == State::downed; t += kFrame) {
        g.machine.Hold(1, true, g.now);
        g.Step();
    }
    REQUIRE(g.machine.Now() == State::up);
    g.world_held = true;
    CHECK(g.Run(15 * kS).guard == Guard::shielded);
    g.world_held = false;
    CHECK(g.Run(kS).guard == Guard::shielded);
    CHECK(g.Run(2 * kS).guard == Guard::last_stand);

    Game f;  // the game's own death at no life, its fairy frozen by the pick
    f.run.on = true;
    f.bottled_fairy = true;
    f.life = 0;
    f.Run(2 * kS);
    f.world_held = true;
    CHECK(f.Run(20 * kS).state == State::up);
    f.world_held = false;
    CHECK(f.Run(3 * kS).state == State::up);
    f.life = 40;
    CHECK(f.Step().state == State::up);
    CHECK_FALSE(f.Saw(Event::died));
}

TEST_CASE("dbno held: the reviver's view of a downed player's clock takes no time off for the pick, nor after it") {
    CoopDbno::Roster roster;
    roster.Set(proto::DbnoStatus{2, State::downed, 300, 0, 0, 50}, 5 * kS);
    for (std::uint64_t t = 5 * kS; t <= 25 * kS; t += kFrame) roster.Held(t);   // (no DBNO_STATE comes meanwhile)
    REQUIRE(roster.Downed(2));
    CHECK(CoopDbno::Roster::LeftUs(*roster.Downed(2), 25 * kS) == 30 * kS);
    CHECK(CoopDbno::Roster::LeftUs(*roster.Downed(2), 27 * kS) == 28 * kS);
}

TEST_CASE("dbno held: a reviver who leaves in the pick is dropped after it, and the bleed-out runs on") {
    Game g;
    g.run.on = true;
    g.Down();
    for (int i = 0; i < 20; ++i) {
        g.machine.Hold(1, true, g.now);
        g.Step();
    }
    g.world_held = true;
    const Output held = g.Run(5 * kS);
    REQUIRE(held.reviver == 1);
    g.team = {Mate(2, {50, 0, 0})};
    g.Run(5 * kS);
    g.world_held = false;
    const Output after = g.Run(2 * kS);
    CHECK(after.reviver == 0);
    CHECK(after.progress == 0.0f);
    CHECK(after.left_us < held.left_us);
}

TEST_CASE("dbno held: no run, no pick: the party flag is off until the level glue sets it") {
    CHECK_FALSE(CoopRogue::PartyHeld());
    CHECK_FALSE(Input{}.world_held);
    CoopRogue::SetPartyHeld(true);
    CHECK(CoopRogue::PartyHeld());
    CoopRogue::SetPartyHeld(false);
    CHECK_FALSE(CoopRogue::PartyHeld());
}

TEST_CASE("owner-trial-pick-while-downed-0152: a B pressed under a run's page is no revive until let go") {
    CoopDbno::PagePress b;
    // No page: the button as it is held.
    CHECK_FALSE(b.Step(false, false));
    CHECK(b.Step(true, false));
    // Held from before the page opened: the revive goes on.
    CHECK(b.Step(true, true));
    CHECK(b.Step(true, false));
    CHECK_FALSE(b.Step(false, true));
    // Pressed under it: the page's, also over its close, until let go.
    CHECK_FALSE(b.Step(true, true));
    CHECK_FALSE(b.Step(true, false));
    CHECK_FALSE(b.Step(false, false));
    CHECK(b.Step(true, false));
}

// fix-revive-b-in-menu-0153: beside a downed teammate B never reached the game's - / + menu (no back, no close) and
// filled the revive ring from inside it. One pad read and one frame as OnPad and Frame run them.
namespace {
struct ReviverRead {
    CoopDbno::MenuPress b_press;
    CoopDbno::UpPad up_pad;
    CoopDbno::Reviver reviver;
    std::uint64_t now = 1'000'000;
    bool game_b = false;         // the game got B
    CoopDbno::Reviver::Out out;  // the frame after it

    void Read(bool b, bool menu, bool beside = true) {
        namespace pad = CoopDbno::pad;
        CoopDbno::Pad in;
        in.buttons = kPadR | pad::a | (b ? pad::b : 0);
        in.stick = {12000, -3000, 500, 0};
        const bool button = b_press.Step(b, menu);
        const CoopDbno::Pad got = up_pad.Step(in, reviver.TakesButton(), menu, false);
        CHECK((got.buttons | pad::b) == (in.buttons | pad::b));  // everything but B always goes on
        CHECK(got.stick == in.stick);
        game_b = (got.buttons & pad::b) != 0;
        now += 16'667;
        std::vector<CoopDbno::Fallen> fallen;
        if (beside) fallen.push_back({2, "spot00", {0.5f, 0, 0}});
        out = reviver.Frame(now, true, button, {0, 0, 0}, std::string("spot00"), fallen);
    }
};
}  // namespace

TEST_CASE("fix-revive-b-in-menu-0153: no menu: B beside a downed teammate is the revive, as before") {
    ReviverRead r;
    r.Read(false, false);
    CHECK(r.out.target == 2);
    r.Read(true, false);
    CHECK_FALSE(r.game_b);
    CHECK(r.out.holding);
    r.Read(false, false);
    CHECK_FALSE(r.out.holding);
    // Nobody down in reach: B is the game's.
    r.Read(false, false, false);
    r.Read(true, false, false);
    CHECK(r.game_b);
    CHECK_FALSE(r.out.holding);
}

TEST_CASE("fix-revive-b-in-menu-0153: under a game menu B is the menu's, no revive until let go") {
    ReviverRead r;
    r.Read(false, false);
    r.Read(false, true);
    r.Read(true, true);
    CHECK(r.game_b);
    CHECK(r.out.target == 2);
    CHECK_FALSE(r.out.holding);
    CHECK_FALSE(r.out.send.has_value());
    // That B closed the menu and is still held: no revive, and none of it to the game (no roll).
    r.Read(true, false);
    CHECK_FALSE(r.game_b);
    CHECK_FALSE(r.out.holding);
    r.Read(true, false);
    CHECK_FALSE(r.out.holding);
    // Let go, pressed again: the revive.
    r.Read(false, false);
    r.Read(true, false);
    CHECK(r.out.holding);
}

TEST_CASE("fix-revive-b-in-menu-0153: a revive hold under way ends as the menu comes up and does not shut the menu") {
    ReviverRead r;
    r.Read(false, false);
    r.Read(true, false);
    REQUIRE(r.out.holding);
    r.Read(true, true);
    CHECK_FALSE(r.out.holding);
    REQUIRE(r.out.send.has_value());
    CHECK(r.out.send->target == 2);
    CHECK_FALSE(r.out.send->holding);
    CHECK_FALSE(r.game_b);  // the revive's B: no new press for the menu
    r.Read(true, true, false);  // also when the teammate is up again meanwhile
    r.Read(true, true, false);
    CHECK_FALSE(r.game_b);
    r.Read(false, true);
    r.Read(true, true);
    CHECK(r.game_b);
    CHECK_FALSE(r.out.holding);
}

TEST_CASE("fix-revive-b-in-menu-0153: a teammate coming into reach under the menu takes no B from it") {
    ReviverRead r;
    r.Read(false, false, false);
    r.Read(true, true, false);
    CHECK(r.game_b);
    r.Read(true, true);
    r.Read(true, true);
    CHECK(r.game_b);
    CHECK_FALSE(r.out.holding);
    r.Read(true, false);
    r.Read(true, false);
    CHECK_FALSE(r.out.holding);
}

// ---- fix-down-menu-held-press-0152: downed or watching, an A or B held as a menu opens is no new press for it ----
TEST_CASE("fix-down-menu-held-press-0152: downed or watching, an A or B held as the menu opens stays out until let go") {
    namespace pad = CoopDbno::pad;
    for (const auto state : {State::downed, State::spectating}) {
        for (const std::uint64_t button : {pad::a, pad::b}) {
            CoopDbno::UpPad p;
            CoopDbno::Pad in;
            in.buttons = button | kPadR | kPadUp | pad::minus;
            in.stick = {12000, -3000, 500, 7};
            // No menu: the rules' pad, as before.
            CHECK(p.StepDown(state, false, in, false, false) == CoopDbno::DownOrWatchPad(state, false, in));
            CHECK(p.StepDown(state, false, in, true, false) == CoopDbno::DownOrWatchPad(state, false, in, true));
            // The menu comes up over the held button: kept from it; R, the D-pad and the whole sticks work.
            CoopDbno::Pad want = in;
            want.buttons &= ~button;
            for (int i = 0; i < 3; ++i) CHECK(p.StepDown(state, false, in, false, true) == want);
            // The other of the two is a new press: the menu's at once.
            CoopDbno::Pad both = in;
            both.buttons |= pad::a | pad::b;
            CHECK(p.StepDown(state, false, both, false, true).buttons == (both.buttons & ~button));
            // Let go and pressed again: the menu's.
            CHECK(p.StepDown(state, false, want, false, true) == want);
            CHECK(p.StepDown(state, false, in, false, true) == in);
            CHECK(p.StepDown(state, false, in, false, true) == in);
            // Held over the close: the rules' pad; the menu up once more over it: kept again.
            CHECK((p.StepDown(state, false, in, false, false).buttons & button) == 0);
            CHECK(p.StepDown(state, false, in, false, true) == want);
        }
    }
}

TEST_CASE("fix-down-menu-held-press-0152: a button the game had already, or first pressed in the menu, goes on") {
    namespace pad = CoopDbno::pad;
    CoopDbno::Pad none, in;
    in.buttons = pad::a | pad::b;
    for (const auto state : {State::downed, State::spectating}) {
        CoopDbno::UpPad p;
        CHECK(p.StepDown(state, false, none, false, false) == none);
        CHECK(p.StepDown(state, false, in, false, true) == in);  // pressed in the menu: at once
        // Our own event had the read whole: the held button is no new press.
        CoopDbno::UpPad event;
        CHECK(event.StepDown(state, true, in, false, false) == in);
        CHECK(event.StepDown(state, false, in, false, true) == in);
        // Up with nobody down in reach the game had it too; we go down under the menu.
        CoopDbno::UpPad fell;
        CHECK(fell.Step(in, false, false, false) == in);
        CHECK(fell.Step(in, false, true, false) == in);
        CHECK(fell.StepDown(state, false, in, false, true) == in);
    }
}

TEST_CASE("fix-down-menu-held-press-0152: a kept button stays kept when we go down or are brought up under the menu") {
    namespace pad = CoopDbno::pad;
    CoopDbno::Pad in;
    in.buttons = pad::a | pad::b;
    // The revive's B, the menu, then down: still kept; A was the game's.
    CoopDbno::UpPad fell;
    CHECK(fell.Step(in, true, false, false).buttons == pad::a);
    CHECK(fell.Step(in, true, true, false).buttons == pad::a);
    CHECK(fell.StepDown(State::downed, false, in, false, true).buttons == pad::a);
    // Down with both held, the menu, then revived under it: both kept until let go.
    CoopDbno::UpPad rose;
    CHECK(rose.StepDown(State::downed, false, in, false, false).buttons == 0);
    CHECK(rose.StepDown(State::downed, false, in, false, true).buttons == 0);
    CHECK(rose.Step(in, false, true, false).buttons == 0);
    CHECK(rose.Step(CoopDbno::Pad{}, false, true, false).buttons == 0);
    CHECK(rose.Step(in, false, true, false) == in);
}
