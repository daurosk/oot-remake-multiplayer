// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-owner-model-0144 P2: boss copies held unhittable with their owner's (coop_boss_guard.h).
#include <doctest/doctest.h>

#include <map>

#include "coop_boss_guard.h"

using CoopBossGuard::Table;
namespace ga = CoopBossGuard::addr;

namespace {

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kActor = 0x1000;
constexpr std::uint64_t kTable = 0x2000;
constexpr std::uint64_t kMap = 0x3000;
constexpr std::uint64_t kKeys = 0x4000;
constexpr std::uint64_t kValues = 0x5000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            bytes[address + i] = b[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Write(address, &value, sizeof value);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// A boss with three bodies (slot 1 empty): its no-hit map as the game keeps it.
void Boss(FakeGuest& g) {
    g.Put<std::uint64_t>(kActor + ga::kActorComponents, kTable);
    g.Put<std::uint64_t>(kTable + ga::kComponentNoHit, kMap);
    g.Put<std::uint64_t>(kMap + ga::kNoHitKeys, kKeys);
    g.Put<std::uint64_t>(kMap + ga::kNoHitValues, kValues);
    g.Put<std::int32_t>(kMap + ga::kNoHitSlots, 4);
    const std::uint64_t bodies[4] = {0xb0, 0, 0xb2, 0xb3};
    for (int i = 0; i < 4; ++i) {
        g.Put<std::uint64_t>(kKeys + 8 * i, bodies[i]);
        g.Put<std::uint32_t>(kValues + 4 * i, 0);
    }
}

std::vector<CoopPuppet::Call> Frame(Table& t, FakeGuest& g) {
    std::vector<CoopPuppet::Call> calls;
    auto c = t.Step(g, false, 0, kMain);
    while (c) {
        REQUIRE(calls.size() < 16);
        calls.push_back(*c);
        c = t.Step(g, true, 0, kMain);
    }
    return calls;
}

}  // namespace

TEST_CASE("design-boss-owner-model-0144 P2: a copy is held unhittable while its owner's boss is, then let go") {
    CHECK(CoopBossGuard::CopyBoardSwitch(""));
    CHECK_FALSE(CoopBossGuard::CopyBoardSwitch("0"));
    FakeGuest g;
    Boss(g);
    g.Put<std::uint32_t>(kValues + 4 * 3, 1);  // body 0xb3 the game's own no-hit already (bit 0)
    Table t;
    t.Set({{kActor, false}});
    CHECK(Frame(t, g).empty());  // open, nothing of ours: untouched
    t.Set({{kActor, true}});
    auto calls = Frame(t, g);
    // Our bit on every body; the setter only where the value left 0 (0xb0, 0xb2; 0xb3 was the game's already).
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kMain + ga::kNoHitSetter);
    CHECK(calls[0].x[0] == 0xb0);
    CHECK(calls[0].x[1] == 1);
    CHECK(calls[1].x[0] == 0xb2);
    CHECK(g.Get<std::uint32_t>(kValues) == Table::kOurBit);
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 3) == (Table::kOurBit | 1u));
    CHECK(Frame(t, g).empty());  // held: nothing again
    CHECK(t.Totals().closes == 1);
    // The game's own request comes on body 0xb0 meanwhile; then the owner's opens.
    g.Put<std::uint32_t>(kValues, Table::kOurBit | 2u);
    t.Set({{kActor, false}});
    calls = Frame(t, g);
    REQUIRE(calls.size() == 1);  // only 0xb2 was held by us alone; the game's own bits stay
    CHECK(calls[0].x[0] == 0xb2);
    CHECK(calls[0].x[1] == 0);  // (another player's body, Want::player: the same marks, other lines)
    CHECK(g.Get<std::uint32_t>(kValues) == 2u);
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 2) == 0u);
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 3) == 1u);
    CHECK(t.Totals().opens == 1);
    const auto notes = t.TakeNotes();
    CHECK(notes.size() == 2);
}

TEST_CASE("design-boss-owner-model-0144 P2: the key off lets go, a copy gone from the walk is never touched again") {
    FakeGuest g;
    Boss(g);
    Table t;
    t.Set({{kActor, true}});
    REQUIRE(Frame(t, g).size() == 3);
    t.SetOn(false);
    auto calls = Frame(t, g);
    CHECK(calls.size() == 3);
    for (const auto& c : calls) {
        CHECK(c.x[1] == 0);
    }
    CHECK(Frame(t, g).empty());
    // Held again, then gone (deleted, another room): forgotten, its memory left alone.
    t.SetOn(true);
    REQUIRE(Frame(t, g).size() == 3);
    t.Set({});
    g.Put<std::uint32_t>(kValues, 0x77);  // (another actor's memory now)
    CHECK(Frame(t, g).empty());
    CHECK(g.Get<std::uint32_t>(kValues) == 0x77u);
    // An actor with no map read: nothing done.
    Table u;
    u.Set({{0x9000, true}});
    CHECK(Frame(u, g).empty());
}

// fix-phantom-owner-floor-0152: Phantom Ganon's hurt move left the game's no-hit on his controller's own body in a game
// that held him as a copy: no floor held him once that game owned him.
TEST_CASE("boss guard: fix-phantom-owner-floor-0152: the controller body gets its contact back, nothing else does") {
    FakeGuest g;
    Boss(g);
    // [[[[[[actor+0x270]+0x50]+0x20]+0x10]+8]+0x20] = body 0xb2 (slot 2).
    g.Put<std::uint64_t>(kTable + ga::kComponentPhysics, 0x6000);
    g.Put<std::uint64_t>(0x6000 + ga::kPhysicsBodies, 0x6100);
    g.Put<std::uint64_t>(0x6100 + ga::kBodiesCct, 0x6200);
    g.Put<std::uint64_t>(0x6200 + ga::kCctController, 0x6300);
    g.Put<std::uint64_t>(0x6300 + ga::kControllerBody, 0xb2);
    for (int i = 0; i < 4; ++i) {
        g.Put<std::uint32_t>(kValues + 4 * i, i == 1 ? 0 : 1);  // the game's no-hit on every body
    }
    Table t;
    t.Set({{kActor, false}});
    CHECK(Frame(t, g).empty());  // not due (his painting half, his hurt move): the game's, left alone
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 2) == 1u);

    Table::Want due{kActor};
    due.floor = true;
    t.SetOn(false);  // (LICHII_COOP_BOSS_COPY_BOARD=0 is about the held copies, not this)
    t.Set({due});
    auto calls = Frame(t, g);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].function == kMain + ga::kNoHitSetter);
    CHECK(calls[0].x[0] == 0xb2);
    CHECK(calls[0].x[1] == 0);
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 2) == 0u);
    CHECK(g.Get<std::uint32_t>(kValues) == 1u);  // (his sensors are the game's own matter)
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 3) == 1u);
    CHECK(t.Totals().floors == 1);
    CHECK(t.TakeNotes().size() == 1);
    CHECK(Frame(t, g).empty());  // it has its contact (an owner whose own game ran the step, solo): no call
    CHECK(t.TakeNotes().empty());

    // Another requester holds it too (an invincibility, our own hold): only the hurt move's bit goes, no call.
    g.Put<std::uint32_t>(kValues + 4 * 2, 3u);
    CHECK(Frame(t, g).empty());
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 2) == 2u);

    // A chain that does not read, or a body the map does not have: nothing done.
    g.Put<std::uint32_t>(kValues + 4 * 2, 1u);
    g.Put<std::uint64_t>(0x6300 + ga::kControllerBody, 0xb9);
    CHECK(Frame(t, g).empty());
    g.Put<std::uint64_t>(0x6200 + ga::kCctController, 0);
    CHECK(Frame(t, g).empty());
    CHECK(g.Get<std::uint32_t>(kValues + 4 * 2) == 1u);
}
