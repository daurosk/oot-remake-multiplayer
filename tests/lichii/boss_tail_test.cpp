// SPDX-License-Identifier: GPL-3.0-or-later
// ganon-tail: his tail is closed until his down opens it, for a time or a share of his life (coop_boss_tail.h).
#include "../../lichii/hook/coop_boss_tail.h"

#include <doctest/doctest.h>

#include <string>

using namespace CoopBossTail;

namespace {
struct Fight {
    Tail tail;
    Tail::Look look{0x1000, 0x2000, 36, false, false, false, true, true};
    std::uint64_t now = 100'000;

    std::string See(std::uint64_t ms = 100) { return tail.See(look, now += ms); }
    void For(std::uint64_t ms) {
        for (std::uint64_t t = 0; t < ms; t += 100) See();
    }
    State Is() const { return tail.Now(now); }
};
}  // namespace

TEST_CASE("ganon tail: closed takes nothing on the tail, open and the game's own take all") {
    CHECK(Taken(State::closed, kTailPart, 2) == 0);
    CHECK(Taken(State::closed, kTailPart | 1u, 2) == 0);
    CHECK(Taken(State::closed, 1u << 5, 2) == 2);  // (his head: the light arrow's down is the game's)
    CHECK(Taken(State::open, kTailPart, 2) == 2);
    CHECK(Taken(State::game, kTailPart, 2) == 2);
    CHECK(Taken(State::closed, kTailPart, 0) == 0);
}

TEST_CASE("ganon tail: his down opens it for its time, once per down") {
    Fight f;
    CHECK_FALSE(f.See().empty());
    CHECK(f.Is() == State::closed);
    f.For(3'000);
    CHECK(f.Is() == State::closed);
    f.look.down = true;
    CHECK(f.See().starts_with("open: he is down"));
    f.For(kNumbers.open_ms - 100);
    CHECK(f.Is() == State::open);
    f.See();
    CHECK(f.Is() == State::closed);
    f.For(3'000);  // (still the same down)
    CHECK(f.Is() == State::closed);
    f.look.down = false;
    f.For(300);
    f.look.down = true;  // (from one down animation into the next)
    f.See();
    CHECK(f.Is() == State::closed);
    f.look.down = false;
    f.For(kNumbers.up_ms);
    f.look.down = true;
    f.See();
    CHECK(f.Is() == State::open);
}

TEST_CASE("ganon tail: a share of his life closes it before its time") {
    Fight f;
    f.See();
    f.look.down = true;
    f.See();
    f.look.life -= f.look.open_life - 1;
    f.See();
    CHECK(f.Is() == State::open);
    f.look.life -= 1;
    f.See();
    CHECK(f.Is() == State::closed);
}

TEST_CASE("ganon tail: it opens by itself only after a long time with no opening") {
    Fight f;
    f.See();
    f.For(kNumbers.unopened_ms - 100);
    CHECK(f.Is() == State::closed);
    f.See();
    CHECK(f.Is() == State::open);
    f.For(kNumbers.open_ms);
    CHECK(f.Is() == State::closed);
}

TEST_CASE("ganon tail: the game's own alone, with the option off, beaten, or not seen") {
    Fight f;
    f.look.on = false;
    CHECK(f.See().empty());
    CHECK(f.Is() == State::game);
    f.look.on = true;
    f.See();
    CHECK(f.Is() == State::closed);
    CHECK(f.tail.Now(f.now + kFreshMs + 1) == State::game);  // (left the fight: nothing sees him)
    CHECK(f.tail.Seen(f.now + kFreshMs + 1).boss == 0);
    f.look.on = false;  // (the other player went down)
    CHECK_FALSE(f.See().empty());
    CHECK(f.Is() == State::game);
    f.look.on = true;
    f.See();
    f.look.life = 0;
    f.See();
    CHECK(f.Is() == State::game);
    f.look.life = 36;
    f.See();
    f.tail.Forget();  // (a save loaded)
    CHECK(f.Is() == State::game);
}

TEST_CASE("ganon tail: a hitch does not use an opening up, another body starts anew") {
    Fight f;
    f.See();
    f.look.down = true;
    f.See();
    f.See(20'000);  // (a slow load)
    CHECK(f.Is() == State::open);
    f.look.actor = 0x3000;
    f.look.down = false;
    f.See();
    CHECK(f.Is() == State::closed);
    CHECK_FALSE(f.tail.AttackDue(f.now));
}

TEST_CASE("ganon tail: the owner asks an attack after an opening, when he is up") {
    Fight f;
    f.See();
    CHECK_FALSE(f.tail.AttackDue(f.now));
    f.look.down = true;
    f.For(kNumbers.open_ms + 200);
    CHECK(f.Is() == State::closed);
    // Still down: the same attack gets him up, a few asks of its own.
    for (int i = 0; i < kNumbers.up_asks; ++i) {
        CHECK(f.tail.AttackDue(f.now));
        f.tail.AttackAsked(f.now);
        CHECK_FALSE(f.tail.AttackDue(f.now));
        f.For(kNumbers.attack_again_ms + 200);
    }
    CHECK_FALSE(f.tail.AttackDue(f.now));
    f.look.down = false;
    f.look.hurt = true;
    f.See();
    CHECK_FALSE(f.tail.AttackDue(f.now));
    f.look.hurt = false;
    f.See();
    CHECK(f.tail.AttackDue(f.now));

    SUBCASE("a copy never asks") {
        f.look.ours = false;
        f.See();
        CHECK_FALSE(f.tail.AttackDue(f.now));
        f.look.ours = true;  // (handed over: the new owner asks)
        f.See();
        CHECK(f.tail.AttackDue(f.now));
    }
    SUBCASE("asked once, then seen") {
        f.tail.AttackAsked(f.now);
        CHECK_FALSE(f.tail.AttackDue(f.now));
        f.look.attacking = true;
        CHECK(f.See().starts_with("his attack"));
        f.look.attacking = false;
        f.For(2'000);
        CHECK_FALSE(f.tail.AttackDue(f.now));
    }
    SUBCASE("never seen: a few times, then left to him") {
        int asked = 0;
        for (int i = 0; i < 100; ++i) {
            if (f.tail.AttackDue(f.now)) {
                f.tail.AttackAsked(f.now);
                ++asked;
            }
            f.See();
        }
        CHECK(asked == kNumbers.attack_asks);
    }
}

TEST_CASE("ganon tail: a copy whose clock is another than its owner's opens with the first life he loses") {
    Fight f;
    f.look.ours = false;
    f.See();
    f.For(20'000);
    CHECK(f.Is() == State::closed);
    f.look.life -= 2;
    CHECK(f.See().starts_with("open: he loses life"));
    CHECK(f.Is() == State::open);
    f.look.life -= f.look.open_life - 2;  // (that first hit is part of this opening's share)
    f.See();
    CHECK(f.Is() == State::closed);
    f.look.life -= 2;  // the last hits of the same opening, told late
    f.See();
    CHECK(f.Is() == State::closed);

    Fight owner;  // the owner knows its own openings: what he loses there otherwise opens nothing
    owner.See();
    owner.For(20'000);
    owner.look.life -= 2;
    owner.See();
    CHECK(owner.Is() == State::closed);
}

TEST_CASE("ganon tail: the owner leaves in the middle, and it still opens by itself in time") {
    Fight f;
    f.look.ours = false;
    f.See();
    f.For(30'000);
    f.look.ours = true;  // ours now: the wait goes on
    f.For(kNumbers.unopened_ms - 30'000 - 100);
    CHECK(f.Is() == State::closed);
    f.See();
    CHECK(f.Is() == State::open);
}

TEST_CASE("ganon tail: an opening takes less of his life with more players") {
    for (const std::int32_t most : {6, 8, 9}) {
        CAPTURE(most);
        Tail tail;
        Tail::Look look;
        look.actor = 0x1000;
        look.life = 36;
        look.on = look.ours = true;
        look.open_life = most;
        std::uint64_t now = 1000;
        const auto see = [&] { return tail.See(look, now += 100); };
        for (int i = 0; i < 20; ++i) see();
        look.down = true;
        see();
        REQUIRE(tail.Now(now) == State::open);
        look.life -= most - 1;
        see();
        CHECK(tail.Now(now) == State::open);
        look.life -= 1;
        see();
        CHECK(tail.Now(now) == State::closed);
    }
}

TEST_CASE("ganon tail: every opening lasts 7 s, the one by itself after 60 s too") {
    for (const bool down : {true, false}) {
        CAPTURE(down);
        Tail tail;
        Tail::Look look;
        look.actor = 0x1000;
        look.life = 36;
        look.on = look.ours = true;
        std::uint64_t now = 1000;
        const auto see = [&] { tail.See(look, now += 100); };
        for (int i = 0; i < 20; ++i) see();
        REQUIRE(tail.Now(now) == State::closed);
        look.down = down;
        for (int i = 0; i < 700 && tail.Now(now) != State::open; ++i) see();
        REQUIRE(tail.Now(now) == State::open);
        const std::uint64_t from = now;
        for (int i = 0; i < 200 && tail.Now(now) == State::open; ++i) see();
        CHECK(now - from >= 7'000);
        CHECK(now - from <= 7'200);
    }
}

// ganon-stands-still-580, the order in the game: in a Life step the blade reads the other's guard word BEFORE our hook
// (main+0x49d9a0, our hook main+0x49dcb0). So the word must already be on Ganon when our Link's step begins: written in
// his step's hook and left there.
TEST_CASE("ganon tail: the bounce word is on him at every blade's read while closed") {
    using CoopPvpNative::GuardWord;
    using CoopPvpNative::HeldWord;
    constexpr std::uint64_t kLife = 0x1000;
    HeldWord held;
    GuardWord word{CoopPvpNative::kGuardTypeNotSet, 0x01};  // the game's own, as the Life has it
    const auto his_step = [&](State state) {
        if (const auto w = TailWord(held, kLife, state, word)) word = *w;
    };
    his_step(State::closed);
    for (int frame = 0; frame < 3; ++frame) {
        // Our Link's step: the blade's read comes first.
        CHECK(word.type == CoopPvpNative::kGuardSuccessRepelAttacker);
        CHECK((word.flags & CoopPvpNative::kDefenderWordBit) != 0);
        his_step(State::closed);
    }
    his_step(State::open);
    CHECK(word.type == CoopPvpNative::kGuardTypeNotSet);
    CHECK(word.flags == 0x01);
    // A word the game wrote itself stays.
    his_step(State::closed);
    word = GuardWord{CoopPvpNative::kGuardSuccess, 0x01};
    his_step(State::game);
    CHECK(word.type == CoopPvpNative::kGuardSuccess);
}
