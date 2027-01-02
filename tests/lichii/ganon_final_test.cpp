// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>

#include "coop_ganon_down_time.h"
#include "coop_ganon_final.h"

namespace F = CoopGanonFinal;
namespace D = CoopGanonDownTime;

namespace {
struct Fight {
    F::Downs downs;
    F::Look look;
    std::uint64_t now = 100'000;
    Fight() {
        look.actor = 7;
        look.life = 18;
        look.eye_stage = look.ours = look.fight = look.on = true;
    }
    F::Said See(std::uint64_t ms = 100) {
        now += ms;
        return downs.See(look, now);
    }
    void For(std::uint64_t ms) {
        for (std::uint64_t t = 0; t < ms; t += 100) See();
    }
    void Break() { look.eye_broken = look.down = true; }
};

struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i];
    }
    D::Read read = [this](std::uint64_t at, void* out, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const auto b = bytes.find(at + i);
            if (b == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = b->second;
        }
        return true;
    };
    D::Write write = [this](std::uint64_t at, float v) {
        Put(at, v);
        return true;
    };
    float F32(std::uint64_t at) const {
        float v = 0;
        read(at, &v, sizeof v);
        return v;
    }
};

constexpr std::uint64_t kMain = 0x80020000, kGanon = 0x1000, kEntry = 0x9000;
// His parameters as the game lays them out: two nodes, his light-arrow times under the first.
void Lay(Memory& m) {
    namespace B = CoopGohmaBrood::addr;
    m.Put<std::uint64_t>(kGanon + B::kComponents, 0x2000);
    m.Put<std::uint64_t>(0x2000 + B::kParams, 0x3000);
    m.Put<std::uint32_t>(0x3000 + B::kParamCount, 1);
    m.Put<std::uint64_t>(0x3000 + B::kParamList, 0x4000);
    m.Put<std::uint64_t>(0x4000, 0x4100);
    m.Put<std::uint32_t>(0x4100, D::addr::kBossCommonHash);
    m.Put<std::uint64_t>(0x4108, 0x5000);
    m.Put<std::uint64_t>(0x5000 + B::kResourceParam, 0x6000);
    m.Put<std::uint64_t>(0x6000, kMain + D::addr::kBossCommonVtable);
    m.Put<std::uint8_t>(0x6000 + D::addr::kTimesSet, 1);
    m.Put<std::uint64_t>(0x6000 + D::addr::kTimes + D::addr::kTreeRoot, 0x7000);
    m.Put<std::uint64_t>(0x7000 + D::addr::kNodeHash, 0x10);  // another entry, its hash is less
    m.Put<std::uint64_t>(0x7000 + D::addr::kNodeMore, 0x8000);
    m.Put<std::uint64_t>(0x7000 + D::addr::kNodeLess, 0);
    m.Put<std::uint64_t>(0x8000 + D::addr::kNodeHash, D::addr::kLightArrowHash);
    m.Put<std::uint64_t>(0x8000 + D::addr::kNodeEntry, kEntry);
    m.Put<std::uint64_t>(kEntry, 0x1234);
    m.Put(kEntry + D::addr::kBefore, 180.0f);
    m.Put(kEntry + D::addr::kAfter, 65.0f);
    m.Put(kEntry + D::addr::kMore, 65.0f);
    for (const auto at : {D::addr::kBeforeSet, D::addr::kAfterSet, D::addr::kMoreSet}) {
        m.Put<std::uint8_t>(kEntry + at, 1);
    }
}
}  // namespace

TEST_CASE("ganon last stage: three downs of 7 s, each time got up, then his eye is whole again") {
    Fight f;
    f.See();
    for (int down = 1; down <= 2; ++down) {
        CAPTURE(down);
        f.Break();
        CHECK(f.See() == F::Said::down);
        CHECK(f.downs.Count() == down);
        f.For(CoopGanonRaid::kOpenMs - 300);
        CHECK(f.downs.UpDue(f.now) == 0);
        f.For(400);
        CHECK(f.downs.UpDue(f.now) == 7);
        f.downs.Asked(f.now);
        CHECK(f.downs.UpDue(f.now) == 0);
        f.look.down = false;
        f.look.life -= 6;
        f.See();
        CHECK_FALSE(f.downs.WholeDue(f.now));  // (one animation goes into the next)
        f.For(F::kNumbers.gap_ms + F::kNumbers.whole_ms + 200);
        CHECK(f.downs.WholeDue(f.now));
        CHECK_FALSE(f.downs.Lifted());
        f.look.eye_broken = false;
        f.See();
        CHECK_FALSE(f.downs.WholeDue(f.now));
    }
}

TEST_CASE("ganon last stage: his share taken gets him up at once, not in the last down") {
    Fight f;
    f.Break();
    f.See();
    f.look.life = 13;
    f.See();
    CHECK(f.downs.UpDue(f.now) == 0);
    f.look.life = 12;
    f.look.down = false;
    f.look.reaction = true;  // (hit after hit: still down)
    f.See();
    CHECK(f.downs.UpDue(f.now) == 7);

    Fight last;
    last.look.life = 6;
    last.Break();
    last.See();
    last.look.life = 1;
    last.See();
    CHECK(last.downs.UpDue(last.now) == 0);
    last.look.life = 0;
    last.For(20'000);
    CHECK(last.downs.UpDue(last.now) == 0);  // (he dies: nothing is asked)
}

TEST_CASE("ganon last stage: one who stays down may be finished in this down, so the fight always ends") {
    Fight f;
    f.Break();
    f.See();
    f.For(CoopGanonRaid::kOpenMs);
    bool stays = false;
    int asked = 0;
    for (int i = 0; i < 100; ++i) {
        if (f.downs.UpDue(f.now) != 0) {
            f.downs.Asked(f.now);
            ++asked;
        }
        stays = f.See() == F::Said::stays || stays;
    }
    CHECK(asked == F::kNumbers.asks);
    CHECK(stays);
    CHECK(f.downs.Lifted());
}

TEST_CASE("ganon last stage: the partner goes down or leaves while he lies there: he still gets up, or may be finished") {
    for (const bool late : {false, true}) {
        Fight f;
        f.Break();
        f.See();
        f.For(late ? CoopGanonRaid::kOpenMs - 200 : 1'000);
        f.look.on = false;  // (the share still limits this down: CoopBossDown::Budget keeps its others)
        f.look.life = 12;
        if (late) {
            f.look.life = 14;
            f.For(400);
        } else {
            f.See();
        }
        CHECK(f.downs.UpDue(f.now) == 7);
        bool stays = false;
        for (int i = 0; i < 100; ++i) {
            if (f.downs.UpDue(f.now) != 0) f.downs.Asked(f.now);
            stays = f.See() == F::Said::stays || stays;
        }
        CHECK(stays);
        CHECK(f.downs.Lifted());
    }
    // Gone after the 7 s, between two asks; the next down is the one left's own.
    Fight f;
    f.Break();
    f.See();
    f.For(CoopGanonRaid::kOpenMs);
    REQUIRE(f.downs.UpDue(f.now) == 7);
    f.downs.Asked(f.now);
    f.look.on = false;
    f.For(F::kNumbers.again_ms);
    CHECK(f.downs.UpDue(f.now) == 7);
    f.look.down = false;
    f.For(F::kNumbers.gap_ms + 200);
    f.look.down = true;
    f.For(20'000);
    CHECK(f.downs.Count() == 2);
    CHECK(f.downs.UpDue(f.now) == 0);  // (no share limits it: he may be finished in it)
}

TEST_CASE("ganon last stage: a copy, one player or another stage asks nothing") {
    Fight f;
    SUBCASE("a copy") { f.look.ours = false; }
    SUBCASE("alone") { f.look.on = f.look.fight = false; }
    SUBCASE("the arms") { f.look.eye_stage = false; }
    f.Break();
    f.See();
    f.For(20'000);
    CHECK(f.downs.UpDue(f.now) == 0);
    f.look.down = false;
    f.For(10'000);
    CHECK_FALSE(f.downs.WholeDue(f.now));
    CHECK_FALSE(f.downs.Lifted());
}

TEST_CASE("ganon last stage: a new owner in the middle of a down gets him up by the same clock") {
    Fight f;
    f.look.ours = false;
    f.Break();
    f.See();
    f.For(CoopGanonRaid::kOpenMs);
    CHECK(f.downs.UpDue(f.now) == 0);
    f.look.ours = true;
    f.See();
    CHECK(f.downs.UpDue(f.now) == 7);
}

TEST_CASE("ganon down time: 7 s from any hit in a group fight, the game's own back after it") {
    Memory m;
    Lay(m);
    CHECK(D::EntryOf(kGanon, kMain, m.read) == kEntry);
    D::Keeper k;
    CHECK(k.Set(kGanon, kMain, m.read, m.write) == D::Keeper::Did::set);
    CHECK(k.Was() == D::Times{180.0f, 65.0f, 65.0f});
    CHECK(m.F32(kEntry + D::addr::kBefore) == 210.0f);
    CHECK(m.F32(kEntry + D::addr::kAfter) == 210.0f);
    CHECK(m.F32(kEntry + D::addr::kMore) == 0.0f);
    CHECK(k.Set(kGanon, kMain, m.read, m.write) == D::Keeper::Did::nothing);
    CHECK(k.Restore(m.read, m.write));
    CHECK(m.F32(kEntry + D::addr::kBefore) == 180.0f);
    CHECK(m.F32(kEntry + D::addr::kAfter) == 65.0f);
    CHECK(m.F32(kEntry + D::addr::kMore) == 65.0f);
    CHECK_FALSE(k.Any());
    CHECK_FALSE(k.Restore(m.read, m.write));
}

TEST_CASE("ganon down time: unknown parameters are left alone, and freed ones are not written") {
    Memory m;
    Lay(m);
    m.Put<std::uint64_t>(0x6000, kMain + 0x10);  // another class
    D::Keeper k;
    CHECK(k.Set(kGanon, kMain, m.read, m.write) == D::Keeper::Did::not_found);
    CHECK(k.Set(kGanon, kMain, m.read, m.write) == D::Keeper::Did::nothing);  // (said once)
    CHECK(m.F32(kEntry + D::addr::kBefore) == 180.0f);

    Lay(m);
    REQUIRE(k.Set(kGanon, kMain, m.read, m.write) == D::Keeper::Did::set);
    m.Put<std::uint64_t>(kEntry, 0x9999);  // (something else lives there now)
    CHECK_FALSE(k.Restore(m.read, m.write));
    CHECK(m.F32(kEntry + D::addr::kBefore) == 210.0f);
}
