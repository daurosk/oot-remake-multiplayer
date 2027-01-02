// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>

#include "coop_gohma_brood.h"

using namespace CoopGohmaBrood;

namespace {
Brood::Seen Egg(std::uint64_t address, bool awake, bool made_here = true) {
    return {address, {static_cast<float>(address % 16) * 5.0f, 10.0f, 0.0f}, true, awake, false, made_here};
}
struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i];
    }
    float F(std::uint64_t at) {
        float v = 0;
        read(at, &v, 4);
        return v;
    }
    Read read = [this](std::uint64_t at, void* out, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    };
    Write write = [this](std::uint64_t at, float v) {
        Put(at, v);
        return true;
    };
};
}  // namespace

TEST_CASE("Gohma's brood: the table, and the original fight solo or with the option off") {
    CHECK(For(false, 8) == Rules{});
    CHECK(For(true, 0) == Rules{});
    CHECK(For(true, 1) == Rules{});
    CHECK(For(true, 2) == Rules{8, 12, 115, 85});
    CHECK(For(true, 3) == Rules{8, 12, 120, 78});
    CHECK(For(true, 4) == Rules{8, 12, 125, 70});
    CHECK(For(true, 8) == Rules{8, 12, 135, 60});
    CHECK(For(true, 16) == Rules{8, 12, 140, 50});
    CHECK(For(true, 99) == For(true, 16));
}

TEST_CASE("Gohma's brood: a drop of her three eggs gets its share beside them, once") {
    Brood b;
    const Rules two = For(true, 2);
    const std::vector<Point> players{{0, 0, 20}, {40, 0, -20}};
    CHECK(b.Plan(two, true, {Egg(1, false), Egg(2, false), Egg(3, false)}, players, 1000) == 0);  // in her holder
    CHECK(b.Plan(two, true, {Egg(1, true), Egg(2, false), Egg(3, false)}, players, 1100) == 1);
    CHECK(b.Plan(two, true, {Egg(1, true), Egg(2, true), Egg(3, true)}, players, 1200) == 4);
    CHECK(b.Plan(two, true, {Egg(1, true), Egg(2, true), Egg(3, true)}, players, 1300) == 0);
    REQUIRE(b.All().size() == 5);
    for (const auto& m : b.All()) {
        CHECK(m.at[1] == 10.0f);  // falls from her eggs' height
        for (const auto& o : b.All()) {
            if (o.key != m.key) CHECK(std::hypot(o.at[0] - m.at[0], o.at[2] - m.at[2]) >= Brood::kApartM);
        }
    }
    // Ours, once made, are not eggs of hers: no eggs of an egg.
    std::map<std::uint64_t, std::uint64_t> live;
    for (const auto& m : b.All()) live[m.key] = 100 + m.key;
    b.Bind(live);
    CHECK(b.Ours(101));
    CHECK(b.Plan(two, true, {Egg(1, true), Egg(2, true), Egg(3, true), Egg(101, true)}, players, 1400) == 0);
    b.Keep({1, 2, 3, 101});
    CHECK(b.All().size() == 1);
}

TEST_CASE("Gohma's brood: never more alive than the most, whoever's they are") {
    Brood b;
    std::vector<Brood::Seen> seen;
    for (std::uint64_t i = 0; i < 10; ++i) seen.push_back({50 + i, {30, 0, static_cast<float>(i)}, false, true, false, false});
    seen.push_back(Egg(1, true));
    seen.push_back(Egg(2, true));
    seen.push_back(Egg(3, true));   // 13 alive with hers, over 12
    CHECK(b.Plan(For(true, 2), true, seen, {}, 1000) == 0);
    for (std::size_t i = 0; i < 4; ++i) seen[i].dead = true;   // 9 alive: room for 3 of the 5
    seen[10].address = 4, seen[11].address = 5, seen[12].address = 6;
    CHECK(b.Plan(For(true, 2), true, seen, {}, 30'000) == 3);
}

TEST_CASE("Gohma's brood: a hand-over does not make a drop's extras twice, and drops the ones not made yet") {
    const Rules four = For(true, 4);
    Brood old_owner, new_owner;
    CHECK(old_owner.Plan(four, true, {Egg(1, true)}, {}, 1000) == 1);
    CHECK(new_owner.Plan(four, false, {Egg(1, true, false)}, {}, 1000) == 0);
    CHECK(new_owner.Plan(four, true, {Egg(1, true, false)}, {}, 2000) == 0);
    CHECK(new_owner.Plan(four, true, {Egg(9, true, false)}, {}, 2100) == 0);   // (the old owner's, heard late)
    CHECK(old_owner.Plan(four, false, {Egg(1, true)}, {}, 2000) == 0);
    old_owner.Keep({1});
    CHECK(old_owner.All().empty());
    CHECK(new_owner.Plan(four, true, {Egg(2, true)}, {}, 3000) == 1);   // her next egg, laid here
}

TEST_CASE("Gohma's brood: an egg first seen awake counts when its shared id comes") {
    Brood b;
    const Rules four = For(true, 4);
    CHECK(b.Plan(four, true, {Egg(1, true, false)}, {}, 1000) == 0);
    CHECK(b.Plan(four, true, {Egg(1, true, true)}, {}, 1100) == 1);
    CHECK(b.Plan(four, true, {Egg(1, true, true)}, {}, 1200) == 0);
}

TEST_CASE("Gohma's brood: an extra egg seen before the director tells of it is not hers") {
    Brood b;
    const Rules two = For(true, 2);
    REQUIRE(b.Plan(two, true, {Egg(1, true)}, {}, 1000) == 1);
    const Brood::Made made = b.All()[0];
    Brood::Seen ours{200, made.at, true, false, false, true};   // asleep, in its place
    CHECK(b.Plan(two, true, {Egg(1, true), ours}, {}, 1100) == 0);
    ours.awake = true;
    ours.at[1] -= 6.0f;   // it falls
    CHECK(b.Plan(two, true, {Egg(1, true), ours}, {}, 1200) == 0);
    CHECK(b.All().size() == 1);
    CHECK(b.Plan(two, true, {Egg(1, true), ours}, {}, 6000) == 0);   // given up: still not hers
    b.Keep({1, 200});
    CHECK(b.All().empty());
    CHECK(b.Plan(two, true, {Egg(1, true), ours, Egg(2, true)}, {}, 6100) == 2);   // her next one is
}

TEST_CASE("Gohma's brood: an egg that may be an extra one waits for the director's word, then is told as one (gohma-larvae-end)") {
    Brood b;
    REQUIRE(b.Plan(For(true, 2), true, {Egg(1, true)}, {}, 1000) == 1);
    const Brood::Made made = b.All()[0];
    const Brood::Seen extra{200, made.at, true};
    CHECK(b.Asked(extra));
    CHECK_FALSE(b.Asked(Egg(1, true)));   // hers, apart from it: shared at once
    CHECK(b.Bind({{made.key, 200}}) == std::vector<std::uint64_t>{200});
    CHECK(b.Bind({{made.key, 200}}).empty());
    CHECK_FALSE(b.Asked(extra));
}

TEST_CASE("Gohma's brood: at her death the extra ones go one at a time, hers stay (gohma-larvae-end)") {
    Brood b;
    const auto one = [](std::uint64_t address, bool egg, bool ours, bool extra) {
        Brood::Seen s{address, {}, egg, true};
        s.ours = ours;
        s.extra = extra;
        return s;
    };
    // Hers, two extra larvae, an extra egg not hatched yet, and one another player's game runs.
    std::vector<Brood::Seen> seen{one(1, false, true, false), one(2, false, true, true), one(3, false, true, true),
                                  one(4, true, true, true), one(5, false, false, true)};
    CHECK(b.LetGo(seen, false, 1000).empty());   // she lives
    using List = std::vector<std::uint64_t>;
    CHECK(b.LetGo(seen, true, 1100) == List{2});
    CHECK(b.LetGo(seen, true, 1150).empty());
    seen[1].dead = true;   // dead inside the gap: the next one still waits for it
    CHECK(b.LetGo(seen, true, 1200).empty());
    CHECK(b.LetGo(seen, true, 1099 + Brood::kGoGapMs).empty());
    CHECK(b.LetGo(seen, true, 1100 + Brood::kGoGapMs) == List{3});
    CHECK(b.LetGo(seen, true, 1100 + 2 * Brood::kGoGapMs) == List{4});
    CHECK(b.LetGo(seen, true, 1100 + 3 * Brood::kGoGapMs).empty());
    seen[2].dead = true;
    CHECK_FALSE(b.ToldAgain(4));
    CHECK(b.LetGo(seen, true, 1600 + Brood::kAgainMs) == List{4});   // told, still there: again
    CHECK(b.ToldAgain(4));  // (its life is taken off now, not by a hit)
    seen[3].dead = true;
    seen[4].ours = true;   // its game left: this one runs it now
    CHECK(b.LetGo(seen, true, 6000) == List{5});
    seen[4].dead = true;
    CHECK(b.LetGo(seen, true, 20'000).empty());   // hers is left
}

TEST_CASE("Gohma's brood: the original fight adds nothing") {
    Brood b;
    CHECK(b.Plan(For(true, 1), true, {Egg(1, true), Egg(2, true), Egg(3, true)}, {}, 1000) == 0);
    CHECK(b.Plan(For(false, 4), true, {Egg(4, true)}, {}, 2000) == 0);
}

TEST_CASE("Gohma's brood: the larva's parameters are found, scaled from their values and put back") {
    Memory m;
    const std::uint64_t main = 0x80000000, larva = 0x1000, table = 0x2000, params = 0x3000, list = 0x4000;
    m.Put<std::uint64_t>(larva + addr::kComponents, table);
    m.Put<std::uint64_t>(table + addr::kParams, params);
    m.Put<std::uint32_t>(params + addr::kParamCount, 2);
    m.Put<std::uint64_t>(params + addr::kParamList, list);
    m.Put<std::uint64_t>(list, 0x5000);
    m.Put<std::uint64_t>(list + 8, 0x5100);
    m.Put<std::uint32_t>(0x5000, 0x111);
    m.Put<std::uint32_t>(0x5100, addr::kMovementHash);
    m.Put<std::uint64_t>(0x5108, 0x6000);
    m.Put<std::uint64_t>(0x6000 + addr::kResourceParam, 0x7000);
    CHECK(MovementOf(larva, main, m.read) == 0);   // (not that class: left alone)
    m.Put<std::uint64_t>(0x7000, main + addr::kMovementVtable);
    REQUIRE(MovementOf(larva, main, m.read) == 0x7000);
    CHECK(IntervalOf(larva, main, m.read) == 0);
    for (const Field& f : kSpeedFields) {
        m.Put(0x7000 + f.value, 4.0f);
        m.Put<std::uint8_t>(0x7000 + f.set, 1);
    }
    m.Put<std::uint8_t>(0x7000 + kSpeedFields[1].set, 0);   // not set in this file

    Scaler s;
    CHECK(s.Scale(0x7000, kSpeedFields.data(), 4, 125, m.read, m.write));
    CHECK(m.F(0x7000 + kSpeedFields[0].value) == 5.0f);
    CHECK(m.F(0x7000 + kSpeedFields[1].value) == 4.0f);
    CHECK_FALSE(s.Scale(0x7000, kSpeedFields.data(), 4, 125, m.read, m.write));   // never on top of itself
    CHECK(s.Scale(0x7000, kSpeedFields.data(), 4, 150, m.read, m.write));
    CHECK(m.F(0x7000 + kSpeedFields[0].value) == 6.0f);
    CHECK(s.Restore(m.read, m.write) == 1);
    CHECK(m.F(0x7000 + kSpeedFields[0].value) == 4.0f);

    // Loaded again since: what is there now is the game's.
    CHECK(s.Scale(0x7000, kSpeedFields.data(), 4, 125, m.read, m.write));
    m.Put(0x7000 + kSpeedFields[0].value, 3.0f);
    CHECK(s.Restore(m.read, m.write) == 0);
    CHECK(m.F(0x7000 + kSpeedFields[0].value) == 3.0f);
}

TEST_CASE("Gohma's brood: the parameter classes are the ones a running game showed") {
    CHECK(addr::kMovementVtable == 0x4b38100);
    CHECK(addr::kIntervalVtable == 0x4b72f18);
}

TEST_CASE("Gohma's brood: a value no speed or wait can have is not written") {
    Memory m;
    m.Put<std::uint64_t>(0x7000, 0x1234);
    for (const Field& f : kSpeedFields) {
        m.Put(0x7000 + f.value, 4.0f);
        m.Put<std::uint8_t>(0x7000 + f.set, 1);
    }
    m.Put(0x7000 + kSpeedFields[0].value, 2.0e9f);
    Scaler s;
    CHECK(s.Scale(0x7000, kSpeedFields.data(), 4, 125, m.read, m.write));
    CHECK(m.F(0x7000 + kSpeedFields[0].value) == 2.0e9f);
    REQUIRE(s.Changed(0x7000));
    CHECK(s.Changed(0x7000)->first == 4.0f);
    CHECK(s.Changed(0x7000)->second == 5.0f);
}
