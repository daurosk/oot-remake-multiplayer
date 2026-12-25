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
constexpr std::uint64_t kModel = 0x6000;
constexpr std::uint64_t kBones = 0x7000;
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

// A boss as the game makes it (main+0xa646e0): 9 arbiter indexes, here two controllers in the first.
void Boss(FakeGuest& g) {
    g.Put<std::uint64_t>(kActor + la::kActorComponents, kComponents);
    g.Put<std::uint64_t>(kComponents + la::kLookIk, kLook);
    g.Put<std::uint64_t>(kLook + la::kOwner, kActor);
    g.Put<std::uint64_t>(kComponents + la::kModel, kModel);
    g.Put<std::uint64_t>(kModel + la::kModelBones, kBones);
    g.Put<std::uint8_t>(kLook + la::kEnabled, 1);
    g.Put<std::uint32_t>(kLook + la::kSetCount, 9);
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
    g.Put<std::uint8_t>(kSlots + la::kSlotFlags, 1);  // on, after the game's update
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
    CHECK(t.TakeNotes().size() == 3);  // hears, looks, lets go: once each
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

TEST_CASE("fix-twinrova-beam: the session's end in the boss's scene lets a held look go by the game's own call") {
    FakeGuest g;
    Boss(g);
    Table t;
    t.Set({{kActor, Look(true, 10.0f)}}, 0);
    CHECK(Frame(t, g, 0).size() == 2);
    t.EndSession();
    const auto m = Frame(t, g, 16);
    REQUIRE(m.size() == 1);
    CHECK(m[0].function == la::kDeactivate);
    CHECK(Frame(t, g, 32).empty());
    CHECK(t.Totals().ends == 1);
}

TEST_CASE("fix-twinrova-beam: no call on a body with no model, or whose memory is another's now") {
    FakeGuest g;
    Boss(g);
    Table t;
    t.Set({{kActor, Look(true, 10.0f)}}, 0);
    g.Put<std::uint64_t>(kModel + la::kModelBones, 0);
    CHECK(Frame(t, g, 0).empty());
    g.Put<std::uint64_t>(kModel + la::kModelBones, kBones);
    g.Put<std::uint64_t>(kComponents + la::kModel, 0);
    CHECK(Frame(t, g, 16).empty());
    g.Put<std::uint64_t>(kComponents + la::kModel, kModel);
    g.Put<std::uint64_t>(kLook + la::kOwner, 0x1008);
    CHECK(Frame(t, g, 32).empty());
    g.Put<std::uint64_t>(kLook + la::kOwner, kActor);
    CHECK(Frame(t, g, 48).size() == 2);  // the block, then the start
}

TEST_CASE("fix-twinrova-beam-guest-0152: a sister's broom is read from the game's 9 arbiter indexes") {
    // Koume and Kotake: ExecuteLookIKActivateAndSetLookTarget puts Broom and Broom_Center at index 3 or 4.
    FakeGuest g;
    Boss(g);
    constexpr std::uint64_t kBroomSlots = 0x5800;
    const auto put = [&g](std::uint64_t slots, std::uint32_t i, std::uint32_t controller, float x, std::uint8_t flags) {
        Params p;
        p.controller = controller;
        p.at = {x, 2.0f, 3.0f};
        g.Put(slots + i * la::kSlotSize, p);
        g.Put<std::uint32_t>(slots + i * la::kSlotSize + 0x30, 1);
        g.Put<std::uint8_t>(slots + i * la::kSlotSize + la::kSlotFlags, flags);
    };
    g.Put<std::uint32_t>(kSets + 3 * la::kSetSize, 2);
    g.Put<std::uint64_t>(kSets + 3 * la::kSetSize + la::kSetSlots, kBroomSlots);
    put(kBroomSlots, 0, kBroom, 10.0f, 1);  // (on, after the game's update)
    put(kBroomSlots, 1, kBroom + 1, 10.0f, 1);
    auto look = CoopBossLook::ReadSlots(g, kActor);
    REQUIRE(look);
    REQUIRE(look->slots.size() == 2);
    CHECK(look->slots[0].index == 3);
    CHECK(look->slots[0].active);
    CHECK(look->slots[1].controller == kBroom + 1);

    // The copy makes the game's calls for both, at the owner's place and index.
    Table t;
    t.Set({{kActor, look}}, 0);
    const auto m = Frame(t, g, 0);
    REQUIRE(m.size() == 3);
    CHECK(m[1].function == la::kActivate);
    CHECK(m[1].params.index == 3);
    CHECK(m[1].params.at[0] == 10.0f);
    CHECK(m[2].function == la::kActivate);

    // Ended slots before it never crowd out one that is on.
    constexpr std::uint64_t kOld = 0x6800;
    g.Put<std::uint32_t>(kSets, 5);
    g.Put<std::uint64_t>(kSets + la::kSetSlots, kOld);
    for (std::uint32_t i = 0; i < 5; ++i) put(kOld, i, 0x500 + i, 1.0f, 0);
    look = CoopBossLook::ReadSlots(g, kActor);
    REQUIRE(look);
    REQUIRE(look->slots.size() == coop::protocol::kMaxLookIkSlots);
    CHECK(look->slots[0].controller == kBroom);
    CHECK(look->slots[1].controller == kBroom + 1);

    // Not a component: no count of the game's.
    g.Put<std::uint32_t>(kLook + la::kSetCount, 0x10000);
    CHECK_FALSE(CoopBossLook::ReadSlots(g, kActor));
}

TEST_CASE("fix-twinrova-beam-guest-0152: only the sisters' look is sent") {
    CHECK(CoopBossLook::SendsLook("Enemy_DungeonBoss_Koume"));
    CHECK(CoopBossLook::SendsLook("Enemy_DungeonBoss_Kotake"));
    CHECK_FALSE(CoopBossLook::SendsLook("Enemy_DungeonBoss_Volvagia"));
    CHECK_FALSE(CoopBossLook::SendsLook("Enemy_DungeonBoss_Twinrova"));
    CHECK_FALSE(CoopBossLook::SendsLook("Enemy_DungeonBoss_Barinade"));
}

TEST_CASE("fix-twinrova-beam-guest-0152: the owner says one line per start and end of its boss's look") {
    Table t;
    t.NoteOurs(kActor, "Koume", std::nullopt);
    t.NoteOurs(kActor, "Koume", Look(false, 1.0f));  // ended before we saw it
    CHECK(t.TakeNotes().empty());
    t.NoteOurs(kActor, "Koume", Look(true, 1.0f));
    t.NoteOurs(kActor, "Koume", Look(true, 2.0f));
    CHECK(t.TakeNotes().size() == 1);
    t.NoteOurs(kActor, "Koume", Look(false, 2.0f));
    t.NoteOurs(kActor, "Koume", Look(false, 2.0f));
    CHECK(t.TakeNotes().size() == 1);
}

TEST_CASE("fix-twinrova-beam-guest-r2-0152: a look is on from the game's activate to its deactivate, read after each update") {
    // The slot's flags as the game writes them: activate main+0xc71a20, the component's update main+0x804760 (every frame,
    // before our walk reads), deactivate main+0x890ef0.
    FakeGuest g;
    Boss(g);
    constexpr std::uint64_t kFlags = kSlots + la::kSlotFlags;
    const auto flags = [&g] {
        std::uint8_t f = 0;
        g.Read(kFlags, &f, sizeof f);
        return f;
    };
    const auto update = [&] { g.Put<std::uint8_t>(kFlags, flags() & 0xf9); };
    Params p;
    p.controller = kBroom;
    p.at = {10.0f, 2.0f, 3.0f};
    g.Put(kSlots, p);
    g.Put<std::uint32_t>(kSlots + 0x30, 1);
    g.Put<std::uint8_t>(kFlags, flags() | 3);
    for (int frame = 0; frame < 3; ++frame) {
        update();
        const auto look = CoopBossLook::ReadSlots(g, kActor);
        REQUIRE(look);
        CHECK(look->slots.at(0).active);
    }
    g.Put<std::uint8_t>(kFlags, flags() & 0xfc);
    update();
    const auto look = CoopBossLook::ReadSlots(g, kActor);
    REQUIRE(look);
    CHECK_FALSE(look->slots.at(0).active);
}
