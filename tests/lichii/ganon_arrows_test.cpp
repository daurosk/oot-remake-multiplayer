// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cstring>
#include <map>

#include "coop_brain_state.h"
#include "coop_ganon_arrows.h"
#include "coop_ganon_shock.h"

using namespace CoopGanonArrows;
using A = Arrows::Answer;

namespace {
Look Fight(unsigned up, unsigned helpers = 0, bool ours = true) {
    Look l;
    l.on = true;
    l.ours = ours;
    l.body = 0x1000;
    l.up = up;
    l.helpers = helpers;
    return l;
}
}  // namespace

TEST_CASE("ganon arrows: hits by the players who are up") {
    constexpr unsigned hits[17]{1, 1, 2, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8};
    for (unsigned up = 0; up <= 16; ++up) {
        CAPTURE(up);
        CHECK(Need(up) == hits[up]);
    }
}

TEST_CASE("ganon arrows: alone or with the option off it is the game's") {
    Arrows a;
    a.Walk(Fight(1), 0);
    CHECK_FALSE(a.Held());
    CHECK(a.Hit(1, 10) == A::game);
    Look off = Fight(4);
    off.on = false;
    a.Walk(off, 20);
    CHECK_FALSE(a.Held());
    CHECK(a.Hit(1, 30) == A::game);
    CHECK_FALSE(a.Line());
}

TEST_CASE("ganon arrows: two players put him down, never one of them twice") {
    Arrows a;
    a.Walk(Fight(2), 0);
    CHECK(a.Held());
    CHECK(a.Hit(1, 1000) == A::counted);
    a.Walk(Fight(2), 1010);
    CHECK(a.Line() == std::optional<std::string>("Light Arrow 1 of 2"));
    CHECK_FALSE(a.Line());
    CHECK(a.Hit(1, 3000) == A::again);
    SUBCASE("the other") { CHECK(a.Hit(2, 3000) == A::down); }
    SUBCASE("the same, however late") {
        CHECK(a.Hit(1, 600'000) == A::again);
        CHECK(a.Hits() == 1);
    }
    SUBCASE("no reset by time") {
        a.Walk(Fight(2), 600'000);
        CHECK(a.Hits() == 1);
        CHECK(a.Hit(2, 600'010) == A::down);
    }
    SUBCASE("the other leaves: what is there is enough") {
        CHECK(a.Walk(Fight(1), 4000));
    }
    if (a.Hits() == 2) {
        CHECK_FALSE(a.Held());  // the game may take it
        Look down = Fight(2);
        down.down = true;
        a.Walk(down, 600'100);
        CHECK(a.Hits() == 0);
        a.Walk(Fight(2), 610'000);
        CHECK(a.Held());
        CHECK(a.Hit(1, 610'010) == A::counted);
    }
}

TEST_CASE("ganon arrows: he did not go down, held again and the count stays") {
    Arrows a;
    a.Walk(Fight(2), 0);
    a.Hit(1, 10);
    CHECK(a.Hit(2, 20) == A::down);
    CHECK_FALSE(a.Walk(Fight(2), 100));
    CHECK_FALSE(a.Held());
    CHECK(a.Walk(Fight(2), 20 + kLetMs));  // asked again
    CHECK(a.Hits() == 2);
}

TEST_CASE("ganon arrows: refused while a helper lives and a little after") {
    Arrows a;
    a.Walk(Fight(2), 0);
    CHECK(a.Hit(1, 10) == A::counted);
    a.Walk(Fight(2, 3), 1000);
    CHECK(a.Hit(2, 1010) == A::refused);
    CHECK(a.Hits() == 1);  // what counted stays
    a.Walk(Fight(2), 2000);
    CHECK(a.Hit(2, 2010) == A::refused);
    a.Walk(Fight(2), 1000 + kNumbers.clear_ms);
    CHECK(a.Hit(2, 3010) == A::down);

    a.Line();
    a.Refused(5000);
    CHECK(a.Line() == std::optional<std::string>("Ganon is protected: beat his helpers"));
    a.Refused(6000);
    CHECK_FALSE(a.Line());  // not again so soon
    a.Refused(5000 + kNumbers.say_ms);
    CHECK(a.Line());
}

TEST_CASE("ganon arrows: a tail opened by its own clock keeps the count") {
    Arrows a;
    a.Walk(Fight(2), 0);
    a.Hit(1, 10);
    Look open = Fight(2);
    open.down = true;
    a.Walk(open, 1000);
    CHECK_FALSE(a.Held());
    a.Walk(Fight(2), 7000);
    CHECK(a.Hits() == 1);
}

TEST_CASE("ganon arrows: the count goes to the other games and to a new owner") {
    Arrows owner, other;
    owner.Walk(Fight(5), 0);
    owner.Hit(1, 10);
    owner.Hit(4, 20);
    REQUIRE(Unpack(owner.State()) == std::optional<std::uint16_t>(0b1001));
    Look copy = Fight(5, 0, false);
    copy.theirs = owner.State();
    other.Walk(copy, 30);
    CHECK(other.Line() == std::optional<std::string>("Light Arrow 2 of 3"));
    CHECK(other.Hit(2, 40) == A::game);  // only his owner counts
    other.Walk(Fight(5), 50);            // he is ours now
    CHECK(other.Hits() == 2);
    CHECK(other.Hit(4, 60) == A::again);
    CHECK(other.Hit(2, 70) == A::down);

    // One who joins late and becomes his owner at once.
    Arrows late;
    Look taken = Fight(5);
    taken.theirs = owner.State();
    late.Walk(taken, 80);
    CHECK(late.Hits() == 2);
    CHECK_FALSE(Unpack(-1));
    CHECK_FALSE(Unpack(1 << 16));
}

TEST_CASE("ganon arrows: a new try starts at nothing") {
    Arrows a;
    a.Walk(Fight(2), 0);
    a.Hit(1, 10);
    Look anew = Fight(2);
    anew.body = 0x2000;
    a.Walk(anew, 20);
    CHECK(a.Hits() == 0);
    CHECK(a.Hit(1, 30) == A::counted);
}

TEST_CASE("ganon arrows: a full group, all arrows in the same moment, none lost") {
    for (unsigned up = 2; up <= 16; ++up) {
        CAPTURE(up);
        Arrows a;
        a.Walk(Fight(up), 0);
        unsigned hits = 0;
        A last = A::game;
        for (std::uint8_t p = 1; p <= up && last != A::down; ++p, ++hits) {
            last = a.Hit(p, 1000);
            CHECK((last == A::counted || last == A::down));
        }
        CHECK(last == A::down);
        CHECK(hits == Need(up));
        CHECK(a.Hits() == hits);
    }
}

TEST_CASE("ganon arrows: a hit counted here and one his old owner counted are both kept") {
    Arrows a;
    a.Walk(Fight(6, 0, false), 0);
    Look ours = Fight(6);
    ours.theirs = Pack(0b0001);
    a.Walk(ours, 10);
    CHECK(a.Hit(2, 20) == A::counted);
    a.Walk(ours, 30);  // (his old word, seen again: nothing changes)
    CHECK(a.Hits() == 2);
    CHECK(a.Hit(3, 40) == A::down);
    Look down = ours;
    down.down = true;
    a.Walk(down, 50);
    a.Walk(ours, 60);
    CHECK(a.Hits() == 0);
}

TEST_CASE("ganon arrows: whoever leaves or goes down, those who are up can always do it") {
    for (unsigned all = 2; all <= 16; ++all) {
        for (unsigned hit = 0; hit < Need(all); ++hit) {
            for (unsigned up = 1; up <= all; ++up) {
                CAPTURE(all);
                CAPTURE(hit);
                CAPTURE(up);
                Arrows a;
                a.Walk(Fight(all), 0);
                for (unsigned p = 1; p <= hit; ++p) a.Hit(static_cast<std::uint8_t>(p), 10);
                // The first ones stay up, so as many as can be have hit already.
                bool down = a.Walk(Fight(up), 20);
                bool alone = !a.Held();
                for (unsigned p = 1; p <= up && !down && !alone; ++p) {
                    down = a.Hit(static_cast<std::uint8_t>(p), 30) == A::down;
                }
                CHECK((down || alone));
            }
        }
    }
}

TEST_CASE("ganon arrows: a player whose arrow does nothing is told why, each once in a while") {
    Arrows a;
    a.Walk(Fight(4), 0);
    CHECK(a.Hit(1, 10) == A::counted);
    CHECK(a.In(1));
    CHECK_FALSE(a.In(2));
    CHECK_FALSE(a.In(0));
    a.Walk(Fight(4), 20);
    (void)a.Line();
    a.Again(3000);
    CHECK(a.Line() == std::optional<std::string>("Light Arrow 1 of 2: another player must hit him"));
    a.Again(4000);
    CHECK_FALSE(a.Line());
    a.Refused(4000);  // (the other reason has its own clock)
    CHECK(a.Line() == std::optional<std::string>("Ganon is protected: beat his helpers"));
}

TEST_CASE("ganon arrows: he is put down once for the last arrow, and asked again if he still stands") {
    Arrows a;
    a.Walk(Fight(2), 0);
    CHECK(a.Hit(1, 10) == A::counted);
    CHECK_FALSE(a.TakeGo());
    CHECK(a.Hit(2, 20) == A::down);
    CHECK_FALSE(a.Held());
    CHECK(a.TakeGo());
    CHECK_FALSE(a.TakeGo());
    CHECK(a.Walk(Fight(2), 20 + kLetMs));
    CHECK(a.TakeGo());
    Look down = Fight(2);
    down.down = true;
    a.Walk(down, 2000);
    CHECK_FALSE(a.TakeGo());
    CHECK(a.Hits() == 0);
    a.Walk(Fight(2), 9000);
    CHECK(a.Held());
}

namespace {
struct Body final : CoopPuppet::Guest {
    static constexpr std::uint64_t kBody = 0x10000, kTable = 0x20000, kCondition = 0x30000;
    std::map<std::uint64_t, std::uint8_t> bytes;
    Body() {
        Put(kBody + 0x270, kTable);
        Put(kTable + CoopStatus::kConditionEntry, kCondition);
        Put(kCondition + CoopStatus::kSwitchedOff, std::uint32_t{0});
    }
    template <class T>
    void Put(std::uint64_t at, T v) { Write(at, &v, sizeof v); }
    std::uint32_t Off() {
        std::uint32_t v = 0;
        Read(kCondition + CoopStatus::kSwitchedOff, &v, sizeof v);
        return v;
    }
    bool Read(std::uint64_t at, void* out, std::size_t n) override {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t at, const void* in, std::size_t n) override {
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = static_cast<const std::uint8_t*>(in)[i];
        return true;
    }
};
constexpr std::uint32_t kShock = 1u << 6;
}  // namespace

TEST_CASE("ganon arrows: the light shock is off only while asked, and only our own bit is put back") {
    Body g;
    Shock s;
    const auto there = [](std::uint64_t) { return true; };
    CHECK(s.Run(g, there).empty());  // (solo, the option off: nothing is asked and nothing written)
    CHECK(g.Off() == 0);
    s.Want(Body::kBody);
    CHECK(s.Run(g, there).size() == 1);
    CHECK(g.Off() == kShock);
    CHECK(s.Run(g, there).empty());
    SUBCASE("his AI clears it: off again") {
        g.Put(Body::kCondition + CoopStatus::kSwitchedOff, std::uint32_t{1});
        CHECK(s.Run(g, there).empty());
        CHECK(g.Off() == (kShock | 1u));
    }
    SUBCASE("let in: his other bits stay") {
        g.Put(Body::kCondition + CoopStatus::kSwitchedOff, std::uint32_t{kShock | 3u});
        s.Want(0);
        CHECK(s.Run(g, there).size() == 1);
        CHECK(g.Off() == 3);
        CHECK(s.Run(g, there).empty());
    }
    SUBCASE("gone: nothing written there") {
        s.Want(0);
        CHECK(s.Run(g, [](std::uint64_t) { return false; }).size() == 1);
        CHECK(g.Off() == kShock);
    }
}

TEST_CASE("ganon arrows: a bit his own AI set is not put back by us") {
    Body g;
    Shock s;
    const auto there = [](std::uint64_t) { return true; };
    g.Put(Body::kCondition + CoopStatus::kSwitchedOff, kShock);
    s.Want(Body::kBody);
    CHECK(s.Run(g, there).empty());
    s.Want(0);
    CHECK(s.Run(g, there).empty());
    CHECK(g.Off() == kShock);
}

TEST_CASE("ganon arrows: the count goes along in his owner's state, in its place by key") {
    using namespace CoopBrainState;
    BrainState b;
    b.values = {{1, 7}, {0xffffffff, 8}};
    PutExtra(b, kArrowsKey, Pack(0x8001));
    REQUIRE(b.values.size() == 3);
    CHECK(b.values[1].key == kArrowsKey);
    PutExtra(b, kArrowsKey, Pack(0));
    REQUIRE(b.values.size() == 3);
    const BrainState back = FromKeyed(ToKeyed(b));
    REQUIRE(back.values.size() == 3);
    CHECK(Unpack(back.values[1].value) == std::optional<std::uint16_t>(0));
    b.values.assign(kMaxBrainValues, {2, 0});
    PutExtra(b, kArrowsKey, 1);
    CHECK(b.values.size() == kMaxBrainValues);
}
