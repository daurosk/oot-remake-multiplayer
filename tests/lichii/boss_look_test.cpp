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

// The part of a frame that turns the bones, in the game's order: our place setter for a copy (main+0x4c6580) sets the
// model set's warp bits, our calls, then the actor's calc: the look update (left out while a warp bit is set), the bits
// cleared, the solver. The fake runs our three calls as the game does.
constexpr std::uint64_t kList = 0x7800;
constexpr std::uint64_t kItems = 0x7900;
constexpr std::uint64_t kItem = 0x7a00;
constexpr std::uint64_t kController = 0x8000;
constexpr std::uint64_t kEntries = 0x8800;
constexpr std::uint64_t kWarp = kBones + 0x228;

template <typename T>
T Get(FakeGuest& g, std::uint64_t address) {
    T v{};
    g.Read(address, &v, sizeof v);
    return v;
}

// A sister: Boss with one controller, its nine entries, and the slot of index 4 (as Broom's in the run's logs).
void Sister(FakeGuest& g) {
    Boss(g);
    g.Put<std::uint32_t>(kSets + 4 * la::kSetSize, 1);
    g.Put<std::uint64_t>(kSets + 4 * la::kSetSize + la::kSetSlots, kSlots);
    g.Put<std::uint64_t>(kBones + la::kControllers, kList);
    g.Put<std::uint32_t>(kList + la::kListCount, 1);
    g.Put<std::uint64_t>(kList + la::kListItems, kItems);
    g.Put<std::uint64_t>(kItems, kItem);
    g.Put<std::uint32_t>(kItem + la::kItemName, kBroom);
    g.Put<std::uint64_t>(kItem + la::kItemController, kController);
    g.Put<std::uint8_t>(kController + la::kControllerFlags, 0x40);
    g.Put<std::uint32_t>(kController + la::kEntryCount, 9);
    g.Put<std::uint64_t>(kController + la::kEntries, kEntries);
    g.Put<std::uint64_t>(kMain + la::kNoName, 0x7100aaaa);
}

// Where the solver turns the broom this frame (nullopt: it keeps the bare animation's pitch).
std::optional<float> GameFrame(Table& t, FakeGuest& g, std::uint64_t now, bool placed) {
    constexpr std::uint64_t entry = kEntries + 4 * la::kEntrySize;
    constexpr std::uint64_t flags = kSlots + la::kSlotFlags;
    if (placed) g.Put<std::uint32_t>(kWarp, Get<std::uint32_t>(g, kWarp) | 3);
    for (const Made& m : Frame(t, g, now)) {
        if (m.function == la::kActivate || m.function == la::kSetTarget) {
            g.Put(kSlots, m.params);
            if (m.function == la::kActivate) g.Put<std::uint8_t>(flags, Get<std::uint8_t>(g, flags) | 3);
        } else if (m.function == la::kDeactivate) {
            g.Put<std::uint8_t>(flags, Get<std::uint8_t>(g, flags) & 0xfc);
            g.Put<std::uint8_t>(entry, 0);
            g.Put<std::uint8_t>(entry + 0x2a, 0);
        } else if (m.function == la::kStop) {
            g.Put<std::uint32_t>(kController + la::kStopCount, 0);
        }
    }
    if ((Get<std::uint32_t>(g, kWarp) & 3) == 0) {  // main+0x2c1ea74, then 0x804760
        g.Put<std::uint8_t>(flags, Get<std::uint8_t>(g, flags) & 0xf9);
        if ((Get<std::uint8_t>(g, flags) & 1) != 0 && Get<std::uint8_t>(g, entry + 0x2a) == 0) {
            g.Put<std::uint8_t>(entry, 1);
            g.Put(entry + la::kEntryPlace, Get<std::array<float, 3>>(g, kSlots + 0xc));
        }
    }
    g.Put<std::uint32_t>(kWarp, Get<std::uint32_t>(g, kWarp) & ~3u);  // main+0x2c211e4
    g.Put<std::uint8_t>(entry + 0x2a, 0);
    if (Get<std::uint8_t>(g, entry) == 0 || Get<std::uint32_t>(g, kController + la::kStopCount) != 0) return std::nullopt;
    const auto at = Get<std::array<float, 3>>(g, entry + la::kEntryPlace);
    g.Put(kController + la::kSolverPlace, at);
    return at[0];
}

BossLookIk Broom(bool active, float x) {
    return BossLookIk{{LookIkSlot{kBroom, 5, 1, {x, 143.4f, -157.9f}, {}, 4, active, 1}}};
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

TEST_CASE("fix-twinrova-beam-guest-r3-0152: a copy we place every frame turns its broom from the frame the look comes") {
    // Lane run n3-0823: the look was put on (all lines came), the broom's tip stayed at the bare pose's height for the
    // whole beam (147.1, the owner's 149.2) and the beam met the floor 6 m from it, 9 to 18 m short of the players.
    FakeGuest g;
    Sister(g);
    Table t;
    CHECK_FALSE(GameFrame(t, g, 0, true));
    t.Set({{kActor, Broom(true, 10.0f)}}, 16);  // the sample that brings the owner's shot brings its look
    for (std::uint64_t f = 1; f <= 30; ++f) {
        CHECK(GameFrame(t, g, 16 * f, true) == 10.0f);
    }
    CHECK(Get<std::uint32_t>(g, kEntries + 4 * la::kEntrySize + la::kEntryWord) == 1);
    CHECK(Get<std::uint32_t>(g, kEntries + 4 * la::kEntrySize + la::kEntryVariation) == 5);
    // The game's empty name, as its update puts there: with a variation of 0 the solver reads through this pointer.
    CHECK(Get<std::uint64_t>(g, kEntries + 4 * la::kEntrySize + la::kEntryName) == 0x7100aaaa);
    // One line of what the game's solver made of it, besides hears and looks.
    auto notes = t.TakeNotes();
    REQUIRE(notes.size() == 3);
    CHECK(notes[2].find("turned by the game to 10.0 143.4 -157.9 (stops 0)") != std::string::npos);
    // A frame we do not place it: the game's own update runs too, to the same place.
    CHECK(GameFrame(t, g, 600, false) == 10.0f);
    // The owner's look ends, or she becomes ours in mid-beam: the broom goes back at once, placed or not.
    t.Set({{kActor, std::nullopt}}, 616);
    CHECK_FALSE(GameFrame(t, g, 616, true));
    CHECK_FALSE(GameFrame(t, g, 632, true));
    CHECK_FALSE(GameFrame(t, g, 648, false));
    // The next beam, and the session's end in it.
    t.Set({{kActor, Broom(true, 20.0f)}}, 1000);
    CHECK(GameFrame(t, g, 1000, true) == 20.0f);
    t.EndSession();
    CHECK_FALSE(GameFrame(t, g, 1016, true));
    CHECK(Frame(t, g, 1032).empty());
}

TEST_CASE("fix-twinrova-beam-guest-r3-0152: a stop left on the broom is dropped by the game's own call, once") {
    FakeGuest g;
    Sister(g);
    g.Put<std::uint32_t>(kController + la::kStopCount, 1);
    Table t;
    t.Set({{kActor, Broom(true, 10.0f)}}, 0);
    CHECK_FALSE(GameFrame(t, g, 0, true));
    CHECK(GameFrame(t, g, 16, true) == 10.0f);
    // Another's stop (it stays): asked once only, then the game's word holds.
    g.Put<std::uint32_t>(kController + la::kStopCount, 1);
    const auto m = Frame(t, g, 32);
    REQUIRE(m.size() == 1);
    CHECK(m[0].function == la::kSetTarget);
}

TEST_CASE("fix-twinrova-beam-guest-r3-0152: nothing is written to a body without that controller or entry") {
    FakeGuest g;
    Sister(g);
    Table t;
    const auto writes = [&] {
        const auto before = g.bytes;
        t.Set({{kActor, Broom(true, 10.0f)}}, 0);
        Frame(t, g, 0);
        t.Set({}, 0);
        auto after = g.bytes;
        std::erase_if(after, [](const auto& b) { return b.first >= kBlock && b.first < kBlock + 0x30; });
        auto b2 = before;
        std::erase_if(b2, [](const auto& b) { return b.first >= kBlock && b.first < kBlock + 0x30; });
        return after != b2;
    };
    g.Put<std::uint8_t>(kController + la::kControllerFlags, 0);  // not made yet
    CHECK_FALSE(writes());
    g.Put<std::uint8_t>(kController + la::kControllerFlags, 0x40);
    g.Put<std::uint32_t>(kController + la::kEntryCount, 4);  // no index 4
    CHECK_FALSE(writes());
    g.Put<std::uint32_t>(kController + la::kEntryCount, 9);
    g.Put<std::uint32_t>(kItem + la::kItemName, kBroom + 1);  // another name
    CHECK_FALSE(writes());
    g.Put<std::uint32_t>(kItem + la::kItemName, kBroom);
    g.Put<std::uint64_t>(kMain + la::kNoName, 0);  // no empty name to give it
    CHECK_FALSE(writes());
    g.Put<std::uint64_t>(kMain + la::kNoName, 0x7100aaaa);
    CHECK(writes());
}
