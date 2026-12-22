// SPDX-License-Identifier: GPL-3.0-or-later
// fix-twinrova-beam: a boss copy's bones turn where its owner's do (coop_boss_look.h).
#include <doctest/doctest.h>

#include <map>

#include "coop_boss_look.h"

using CoopBossLook::Params;
using CoopBossLook::Table;
using coop::protocol::BossLookIk;
using coop::protocol::LookIkSlot;
namespace la = CoopBossLook::addr;

namespace {

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kActor = 0x1000;
constexpr std::uint64_t kComponents = 0x2000;
constexpr std::uint64_t kLook = 0x3000;
constexpr std::uint64_t kSets = 0x4000;
constexpr std::uint64_t kSlots = 0x5000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint32_t kBroom = 0x1234;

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
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// A boss with one arbiter index and two controllers.
void Boss(FakeGuest& g) {
    g.Put<std::uint64_t>(kActor + la::kActorComponents, kComponents);
    g.Put<std::uint64_t>(kComponents + la::kLookIk, kLook);
    g.Put<std::uint8_t>(kLook + la::kEnabled, 1);
    g.Put<std::uint32_t>(kLook + la::kSetCount, 1);
    g.Put<std::uint64_t>(kLook + la::kSets, kSets);
    g.Put<std::uint32_t>(kSets, 2);
    g.Put<std::uint64_t>(kSets + la::kSetSlots, kSlots);
}

struct Made {
    std::uint64_t function;
    Params params;
};

// One game frame: the calls made, each with what its params held.
std::vector<Made> Frame(Table& t, FakeGuest& g, std::uint64_t now) {
    std::vector<Made> made;
    auto c = t.Step(g, false, 0, kMain, now);
    while (c) {
        REQUIRE(made.size() < 8);
        Made m{c->function - kMain, {}};
        g.Read(c->x[1], &m.params, sizeof m.params);
        made.push_back(m);
        c = t.Step(g, true, m.function == la::kMalloc ? kBlock : 0, kMain, now);
    }
    return made;
}

BossLookIk Look(bool active, float x, std::uint8_t mode = 1) {
    return BossLookIk{{LookIkSlot{kBroom, 5, 1, {x, 2.0f, 3.0f}, {0.0f, 0.5f, 0.0f}, 0, active, mode}}};
}

}  // namespace

TEST_CASE("fix-twinrova-beam: the owner reads the slots its AI gave a place, on or ended") {
    FakeGuest g;
    CHECK_FALSE(CoopBossLook::ReadSlots(g, kActor));  // no component
    Boss(g);
    CHECK_FALSE(CoopBossLook::ReadSlots(g, kActor));  // never used
    Params p;
    p.controller = kBroom;
    p.variation = 5;
    p.word = 1;
    p.at = {10.0f, 2.0f, 3.0f};
    p.offset = {0.0f, 0.5f, 0.0f};
    g.Put(kSlots, p);
    g.Put<std::uint32_t>(kSlots + 0x30, 1);
    g.Put<std::uint8_t>(kSlots + la::kSlotFlags, 3);
    Params follows = p;  // it follows a target slot of its own game: no place to send
    follows.controller = 0x99;
    follows.kind = 2;
    g.Put(kSlots + la::kSlotSize, follows);
    CHECK(CoopBossLook::ReadSlots(g, kActor) == Look(true, 10.0f));
    g.Put<std::uint8_t>(kSlots + la::kSlotFlags, 0);
    g.Put<std::uint32_t>(kSlots + 0x30, 3);
    CHECK(CoopBossLook::ReadSlots(g, kActor) == Look(false, 10.0f, 3));
    g.Put<std::uint8_t>(kLook + la::kEnabled, 0);
    CHECK_FALSE(CoopBossLook::ReadSlots(g, kActor));
}

TEST_CASE("fix-twinrova-beam: a copy looks where its owner's boss does, follows it and lets go with it") {
    FakeGuest g;
    Boss(g);
    Table t;
    CHECK(Frame(t, g, 0).empty());
    t.Set({{kActor, Look(false, 1.0f, 3)}}, 0);
    CHECK(Frame(t, g, 0).empty());  // ended before we knew it
    // On (also what a late joiner sees first): the block once, the game's activate, at the place at once.
    t.Set({{kActor, Look(true, 10.0f)}}, 1000);
    auto m = Frame(t, g, 1000);
    REQUIRE(m.size() == 2);
    CHECK(m[0].function == la::kMalloc);
    CHECK(m[1].function == la::kActivate);
    CHECK(m[1].params.controller == kBroom);
    CHECK(m[1].params.variation == 5);
    CHECK(m[1].params.at[0] == 10.0f);
    CHECK(m[1].params.offset[1] == 0.5f);
    CHECK(m[1].params.kind == 0x10);
    CHECK(m[1].params.kind2 == 4);
    // Then its Update every frame, eased to a new place.
    t.Set({{kActor, Look(true, 20.0f)}}, 1050);
    m = Frame(t, g, 1100);
    REQUIRE(m.size() == 1);
    CHECK(m[0].function == la::kSetTarget);
    CHECK(m[0].params.variation == 0);
    CHECK(m[0].params.at[0] == doctest::Approx(15.0f));
    t.Set({{kActor, Look(true, 20.0f)}}, 1100);  // the same sample again does not start the ease anew
    CHECK(Frame(t, g, 1150)[0].params.at[0] == doctest::Approx(20.0f));
    // Its end, with the owner's own mode, once.
    t.Set({{kActor, Look(false, 20.0f, 3)}}, 1200);
    m = Frame(t, g, 1200);
    REQUIRE(m.size() == 1);
    CHECK(m[0].function == la::kDeactivate);
    CHECK(m[0].params.controller == kBroom);
    CHECK(m[0].params.variation == 3);  // {controller, mode, index}
    CHECK(m[0].params.word == 0);
    CHECK(Frame(t, g, 1216).empty());
    CHECK(t.Totals().starts == 1);
    CHECK(t.Totals().ends == 1);
    CHECK(t.TakeNotes().size() == 2);
}

TEST_CASE("fix-twinrova-beam: a copy lets go when it becomes ours or is switched off, and a gone one is not touched") {
    FakeGuest g;
    Boss(g);
    Table t;
    t.Set({{kActor, Look(true, 10.0f)}}, 0);
    CHECK(Frame(t, g, 0).size() == 2);
    t.Set({{kActor, std::nullopt}}, 16);  // ours now: our own AI aims
    auto m = Frame(t, g, 16);
    REQUIRE(m.size() == 1);
    CHECK(m[0].function == la::kDeactivate);
    t.Set({{kActor, Look(true, 10.0f)}}, 32);
    CHECK(Frame(t, g, 32).size() == 1);  // (the block is kept)
    t.SetOn(false);
    CHECK(Frame(t, g, 48).at(0).function == la::kDeactivate);
    CHECK(Frame(t, g, 64).empty());
    t.SetOn(true);
    t.Set({{kActor, Look(true, 10.0f)}}, 80);
    CHECK(Frame(t, g, 80).size() == 1);
    t.Set({}, 96);
    CHECK(Frame(t, g, 96).empty());
    // A body with no look-IK component (not made yet): nothing, and it starts when it is there.
    g.Put<std::uint64_t>(kComponents + la::kLookIk, 0);
    t.Set({{kActor, Look(true, 10.0f)}}, 112);
    CHECK(Frame(t, g, 112).empty());
    g.Put<std::uint64_t>(kComponents + la::kLookIk, kLook);
    CHECK(Frame(t, g, 128).at(0).function == la::kActivate);
}
