// Tests for the shared world objects (lichii/hook/coop_world.cpp) and the
// break that is read just before an object leaves the list
// (coop_objects_sync.cpp, Flush). No emulator code.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/host/game_items.hpp"
#include "coop/protocol/codec.hpp"
#include "coop_dungeon.h"
#include "coop_gold_mode.h"
#include "coop_objects_sync.h"
#include "coop_pickups.h"
#include "coop_shop_sale.h"
#include "coop_world.h"

namespace proto = coop::protocol;
using CoopObjects::LifeWrite;
using CoopObjects::Seen;
using CoopObjects::Sync;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "KakarikoVillage_Child";

Seen Pot(std::uint64_t address, std::uint64_t hash, std::int32_t life,
         std::string name = "Obj_Pot_A_01") {
    Seen s;
    s.address = address;
    s.name = std::move(name);
    s.hash = hash;
    s.life = proto::ObjectLife{life, 1};
    s.position = {1.0f, 2.0f, 3.0f};
    return s;
}

struct Step {
    std::vector<proto::Message> send;
    std::vector<LifeWrite> writes;
};

Step Tick(Sync& sync, std::uint64_t now, const std::vector<Seen>& seen, std::uint8_t self = 1) {
    Step step;
    sync.Tick(kScene, self, now, seen, step.send, step.writes);
    return step;
}

template <typename T>
std::vector<T> All(const Step& step) {
    std::vector<T> out;
    for (const auto& m : step.send) {
        if (const auto* t = std::get_if<T>(&m)) {
            out.push_back(*t);
        }
    }
    return out;
}

} // namespace

TEST_CASE("world: the breakables are shared, other world objects are not") {
    for (const char* name : {"Obj_Pot_A_01", "Obj_Pot_A_02_Respawn", "Obj_BrokenBox_A_02",
                             "Obj_LiftRock_A_03", "Obj_BrokenRock_A_01", "Obj_Plant_Grass_A_01",
                             "Obj_SignBoard_A_01", "Obj_Kokiri_Signboard_A_01",
                             "Obj_DodongoCave_CrackWall_A_01", "Obj_ShadowTemple_SkullPot_A_01",
                             "Obj_Kokiri_Beehive_A_01", "Obj_GuidePost_A_02",
                             "Obj_InsideGanonCastle_SpiderWeb_A_01", "Obj_Goron_BrokenRock_A_01",
                             // grass actors with no Obj_Plant_Grass_ name
                             "Land_kokiri_Plant_A_02_DropFixed_03", "Land_Kokiri_Plant_G_01",
                             "Land_Kokiri_Zenmai_A_02", "Obj_Plant_DestructibleGrass_Base",
                             "Obj_Gerudo_PalmFruit_A_01"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsBreakable(name));
        CHECK(CoopObjects::IsShared(name));
    }
    for (const char* name : {"Obj_TBox_A_04", "Obj_Kakariko_Door_A_01", "Obj_StepSwitch_A_01",
                             "Obj_Kakariko_CookingPot_A_01", "Obj_GoronCity_LargePot_A_01",
                             // the escape's falling tower and the last field's scenery: each game's own
                             "Obj_CrumblingGanonCastle_CrumblingRubble_A_01", "Obj_GanonCastle_Rubble_A_01",
                             // the last field's rubble: who gets there later still finds its hearts and arrows
                             "Obj_GanonCastle_BrokenRubble_A_01", "Obj_GanonCastle_BrokenRubble_A_05",
                             "Land_Graveyard_Plants_A_10", "Land_kokiri_Plant_A_01", "Item_Bomb", "Player_Child",
                             "Obj_Gerudo_PalmTree_A_01",
                             "Obj_Pot"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopWorld::IsBreakable(name));
    }
    // audit-minigames-coop-0152: a horseback archery round's pots are each player's own (a kept break would take
    // them from another rider's round).
    CHECK_FALSE(CoopWorld::IsBreakable("Obj_Gerudo_HorsebackArcheryPot_A_01"));
    CHECK_FALSE(CoopObjects::IsShared("Obj_Gerudo_HorsebackArcheryPot_A_01"));
    CHECK(CoopObjects::IsShared("Enemy_Stalchild"));
}

TEST_CASE("world: a pot keeps its placement id") {
    Sync sync;
    Tick(sync, 0, {Pot(0x100, 0x8796851d6bbe37c, 1)});
    const auto id = sync.IdOf(0x100);
    REQUIRE(id);
    CHECK(id->kind == proto::ObjectKind::placed);
    CHECK(id->value == 0x8796851d6bbe37c);
}

TEST_CASE("world: the owner's pot broken, then gone two walks later, still sends life 0") {
    Sync sync;
    Tick(sync, 0, {Pot(0x100, 0x11, 1)});
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    auto first = All<proto::ObjectSample>(Tick(sync, 10 * kMs, {Pot(0x100, 0x11, 1)}));
    REQUIRE(first.size() == 1);
    // Broken: life 0 read, then removed before a sample went (within 50 ms).
    CHECK(All<proto::ObjectSample>(Tick(sync, 20 * kMs, {Pot(0x100, 0x11, 0)})).empty());
    CHECK(All<proto::ObjectSample>(Tick(sync, 25 * kMs, {})).empty());  // missed once
    const auto last = All<proto::ObjectSample>(Tick(sync, 30 * kMs, {}));
    REQUIRE(last.size() == 1);
    CHECK(last[0].id == id);
    REQUIRE(last[0].state.life);
    CHECK(last[0].state.life->life == 0);
    CHECK(sync.Count() == 0);
}

TEST_CASE("world: a pot that leaves with life left (unloaded) sends nothing") {
    Sync sync;
    Tick(sync, 0, {Pot(0x100, 0x11, 1)});
    sync.Receive(proto::ObjectOwner{*sync.IdOf(0x100), 1, 0, 0});
    Tick(sync, 10 * kMs, {Pot(0x100, 0x11, 1)});
    Tick(sync, 15 * kMs, {});
    const auto step = Tick(sync, 20 * kMs, {});
    CHECK(All<proto::ObjectSample>(step).empty());
    CHECK(All<proto::Damage>(step).empty());
}

TEST_CASE("world: a copy broken and gone before 100 ms sends its DAMAGE at once") {
    Sync sync;
    Tick(sync, 0, {Pot(0x100, 0x11, 1)}, 2);
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 3, 0});
    Tick(sync, 10 * kMs, {Pot(0x100, 0x11, 1)}, 2);
    CHECK(All<proto::Damage>(Tick(sync, 20 * kMs, {Pot(0x100, 0x11, 0)}, 2)).empty());
    CHECK(All<proto::Damage>(Tick(sync, 25 * kMs, {}, 2)).empty());  // missed once
    const auto damage = All<proto::Damage>(Tick(sync, 30 * kMs, {}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 3);
    CHECK(damage[0].amount == 1);
}

TEST_CASE("world: the owner's life 0 breaks the copy") {
    Sync sync;
    Tick(sync, 0, {Pot(0x100, 0x11, 1)}, 2);
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, {Pot(0x100, 0x11, 1)}, 2);
    proto::ObjectSample sample;
    sample.id = id;
    sample.epoch = 0;
    sample.state.time.server_time_us = 20 * kMs;
    sample.state.time.sequence = 1;
    sample.state.life = proto::ObjectLife{0, 1};
    sync.Receive(sample);
    const auto step = Tick(sync, 30 * kMs, {Pot(0x100, 0x11, 1)}, 2);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x100);
    CHECK(step.writes[0].life == 0);
}

namespace {

Seen At(Seen s, float x, float z) {
    s.position = {x, 2.0f, z};
    return s;
}

} // namespace

TEST_CASE("world: a rock lifted, thrown and gone near our Link is broken, with no life 0 read") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 2.0f, 0.0f});
    Tick(sync, 0, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 1.0f, 1.0f)});
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 1.0f, 1.0f)});
    // Lifted (it moves with Link), thrown 3 m ahead, then removed.
    Tick(sync, 20 * kMs, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 0.2f, 0.3f)});
    Tick(sync, 30 * kMs, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 3.0f, 0.5f)});
    Tick(sync, 35 * kMs, {});  // missed once
    const auto last = All<proto::ObjectSample>(Tick(sync, 40 * kMs, {}));
    REQUIRE(last.size() == 1);
    REQUIRE(last[0].state.life);
    CHECK(last[0].state.life->life == 0);
}

TEST_CASE("world: a copy thrown and gone near our Link sends its whole life as DAMAGE") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 2.0f, 0.0f});
    Tick(sync, 0, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 1.0f, 1.0f)}, 2);
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 4, 0});
    Tick(sync, 10 * kMs, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), 3.0f, 0.5f)}, 2);
    Tick(sync, 15 * kMs, {}, 2);  // missed once
    const auto damage = All<proto::Damage>(Tick(sync, 20 * kMs, {}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 4);
    CHECK(damage[0].amount == 1);
}

TEST_CASE("world: a breakable gone unmoved, far away, or with no Link seen is not broken") {
    for (const int which : {0, 1, 2}) {
        CAPTURE(which);
        Sync sync;
        if (which != 2) {
            sync.SetPlayer(proto::Vec3{which == 1 ? 50.0f : 0.0f, 2.0f, 0.0f});
        }
        Tick(sync, 0, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), which == 0 ? 4.0f : 1.0f, 1.0f)});
        sync.Receive(proto::ObjectOwner{*sync.IdOf(0x100), 1, 0, 0});
        // 0: under 0.5 m, unmoved, and 4 m from Link (beyond sword reach).
        const float moved = which == 0 ? 4.2f : 8.0f;
        Tick(sync, 10 * kMs, {At(Pot(0x100, 0x11, 1, "Obj_LiftRock_A_03"), moved, 1.0f)});
        Tick(sync, 15 * kMs, {});
        const auto step = Tick(sync, 20 * kMs, {});
        CHECK(All<proto::ObjectSample>(step).empty());
        CHECK(All<proto::Damage>(step).empty());
    }
}

TEST_CASE("world: a crate whose life cannot be read any more has died") {
    Sync sync;
    Seen crate = Pot(0x100, 0x11, 1, "Obj_BrokenBox_A_01");
    Tick(sync, 0, {crate});
    const auto id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, {crate});
    crate.life.reset();  // still in the list, its life object gone
    const auto samples = All<proto::ObjectSample>(Tick(sync, 100 * kMs, {crate}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.life);
    CHECK(samples[0].state.life->life == 0);

    // On a copy the same is our hit, sent to the owner.
    Sync copy;
    Seen c2 = Pot(0x200, 0x11, 3, "Obj_BrokenBox_A_01");
    Tick(copy, 0, {c2}, 2);
    copy.Receive(proto::ObjectOwner{*copy.IdOf(0x200), 1, 0, 0});
    Tick(copy, 10 * kMs, {c2}, 2);
    c2.life.reset();
    Tick(copy, 20 * kMs, {c2}, 2);
    const auto damage = All<proto::Damage>(Tick(copy, 200 * kMs, {c2}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 3);
}

TEST_CASE("world: a crate gone unmoved within sword reach of our Link was broken") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 2.0f, 0.0f});
    const Seen crate = At(Pot(0x100, 0x11, 1, "Obj_BrokenBox_A_01"), 1.3f, 0.2f);
    Tick(sync, 0, {crate});
    sync.Receive(proto::ObjectOwner{*sync.IdOf(0x100), 1, 0, 0});
    Tick(sync, 10 * kMs, {crate});
    Tick(sync, 15 * kMs, {});
    const auto last = All<proto::ObjectSample>(Tick(sync, 20 * kMs, {}));
    REQUIRE(last.size() == 1);
    REQUIRE(last[0].state.life);
    CHECK(last[0].state.life->life == 0);
}

TEST_CASE("world: the foliage probe logs the cut buffer once, then only what changed") {
    const std::uint64_t main = 0x8000000, module = 0x2100000000, holder = 0x2100001000,
                        scene = 0x2100002000, buffer = 0x2100003000;
    std::map<std::uint64_t, std::uint64_t> memory;
    const auto fill = [&](std::uint64_t at, std::size_t words) {
        for (std::size_t i = 0; i < words; ++i) {
            memory.try_emplace(at + 8 * i, 0);
        }
    };
    fill(module, 64);
    fill(holder, 128);
    fill(scene, 128);
    fill(buffer, 64);
    memory[main + 0x4e22540] = module;
    memory[module + 0xf0] = holder;
    memory[holder + 0x338] = scene;
    memory[scene + 0x58] = buffer;
    const CoopWorld::FoliageProbe::ReadWord read =
        [&](std::uint64_t at) -> std::optional<std::uint64_t> {
        const auto it = memory.find(at);
        return it == memory.end() ? std::nullopt : std::optional<std::uint64_t>(it->second);
    };
    CoopWorld::FoliageProbe probe;
    const std::optional<std::array<float, 3>> link{{1.0f, 2.0f, 3.0f}};
    std::vector<std::string> lines;
    const auto look = [&] {
        lines.clear();
        for (int i = 0; i < 4; ++i) {  // it looks on every fourth call
            for (auto& line : probe.Look(read, main, link)) {
                lines.push_back(std::move(line));
            }
        }
    };
    look();
    REQUIRE(lines.size() == 3);  // the path, the scene header, the buffer
    CHECK(lines[0].find("scene 0x2100002000") != std::string::npos);
    CHECK(lines[2].find("cut+0x58 at 0x2100003000") != std::string::npos);
    look();
    CHECK(lines.empty());
    memory[buffer + 0x10] = 0x3f800000;
    look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "foliage: cut+0x58 changed +0x10:0>3f800000 | Link 1.00 2.00 3.00");
    // A word that changes on every look is a counter: six lines, one "noisy", then quiet.
    for (int i = 1; i <= 9; ++i) {
        memory[buffer + 0x18] = i;
        look();
        if (i <= 6) {
            REQUIRE(lines.size() == 1);
            CHECK(lines[0].find("+0x18:") != std::string::npos);
        } else if (i == 7) {
            REQUIRE(lines.size() == 1);
            CHECK(lines[0].find("+0x18:noisy") != std::string::npos);
        } else {
            CHECK(lines.empty());
        }
    }
    memory[buffer + 0x20] = 5;  // a quiet word next to it still shows
    look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("+0x20:0>5") != std::string::npos);
    memory[module + 0x30] = 1;  // the module says off: no scene, as the game reads it
    look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("scene 0 (off)") != std::string::npos);
    memory[module + 0x30] = 0;
    look();
    REQUIRE(lines.size() == 3);  // back: the path and both blocks again
    memory[main + 0x4e22540] = 0;  // scene gone
    look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("scene 0") != std::string::npos);
}

namespace {

// A game's memory as bytes, for the grass cut queue and the cave calls.
struct FakeGame : CoopPuppet::Guest {
    std::map<std::uint64_t, std::uint8_t> bytes;
    void Put(std::uint64_t at, const void* in, std::size_t n) {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) {
            bytes[at + i] = p[i];
        }
    }
    void Word(std::uint64_t at, std::uint64_t v) { Put(at, &v, 8); }
    bool Read(std::uint64_t at, void* out, std::size_t n) override {
        auto* p = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) {
                return false;
            }
            p[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t at, const void* in, std::size_t n) override {
        Put(at, in, n);
        return true;
    }
    CoopWorld::GrassSync::ReadWord Reader() {
        return [this](std::uint64_t at) -> std::optional<std::uint64_t> {
            std::uint64_t v = 0;
            return Read(at, &v, 8) ? std::optional<std::uint64_t>(v) : std::nullopt;
        };
    }
};

constexpr std::uint64_t kMain = 0x8000000, kModule = 0x2100000000, kHolder = 0x2100001000,
                        kFolScene = 0x2100002000, kEntries = 0x2100003000, kSlots = 0x2100004000;
constexpr std::uint64_t kCap = 16;

// The foliage scene with an empty queue of 16 (as seen live, 2026-11-09).
void Setup(FakeGame& g) {
    g.Word(kMain + CoopWorld::kFoliageModule, kModule);
    g.Word(kModule + 0x30, 0xb8);  // bit 0 clear: on
    g.Word(kModule + 0xf0, kHolder);
    g.Word(kHolder + 0x338, kFolScene);
    g.Word(kFolScene + 0x20, kCap);
    g.Word(kFolScene + 0x28, kEntries);
    g.Word(kFolScene + 0x38, 0);
    for (std::uint64_t i = 0; i < kCap; ++i) {
        g.Word(kEntries + 16 * i, 0);
        g.Word(kEntries + 16 * i + 8, i);
    }
    const std::vector<std::uint8_t> zero(0x3c * kCap + 8, 0);
    g.Put(kSlots, zero.data(), zero.size());
}

// The game queues a cut, as 0xb808f0 does: slot pointer, then sequence i + 1.
void GameCuts(FakeGame& g, std::uint64_t slot_index, const CoopWorld::GrassSync::Slot& slot) {
    std::uint64_t i = 0;
    g.Read(kFolScene + 0x38, &i, 8);
    const std::uint64_t at = kSlots + 0x3c * slot_index;  // 4-aligned, as the game's
    g.Put(at, slot.data(), slot.size());
    g.Word(kEntries + 16 * (i % kCap), at);
    g.Word(kEntries + 16 * (i % kCap) + 8, i + 1);
    g.Word(kFolScene + 0x38, i + 1);
}

proto::GrassCut Sword() {
    proto::GrassCut c;
    c.scene = "HyruleField_Child";
    c.position = {189.57f, 157.52f, 24.04f};
    c.radius = 0.525f;
    c.flags = 0x0c;
    c.sweep = {proto::Vec3{189.0f, 157.9f, 24.5f}, proto::Vec3{190.1f, 157.6f, 23.8f},
               proto::Vec3{190.5f, 157.7f, 23.1f}};
    return c;
}

} // namespace

TEST_CASE("grass: a cut slot and its message carry the same cut") {
    const auto slot = CoopWorld::GrassSync::ToSlot(Sword());
    float f = 0.0f;
    std::memcpy(&f, slot.data() + 0x10, 4);
    CHECK(f == doctest::Approx(0.3f));  // the game's own value
    CHECK(slot[0x14] == 0x0c);
    CHECK(CoopWorld::GrassSync::ToMessage(slot, "HyruleField_Child") == Sword());
}

TEST_CASE("grass: our own new cuts are sent once, from the second look on") {
    FakeGame g;
    Setup(g);
    CoopWorld::GrassSync grass;
    const auto slot = CoopWorld::GrassSync::ToSlot(Sword());
    GameCuts(g, 0, slot);  // before we looked: not ours to send
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 1000).empty());
    proto::GrassCut second = Sword();
    second.position[0] = 184.0f;
    GameCuts(g, 1, CoopWorld::GrassSync::ToSlot(second));
    // taken out by the game already: sequence i + capacity
    g.Word(kEntries + 16 * 1 + 8, 1 + kCap);
    proto::GrassCut third = Sword();
    third.position[0] = 178.0f;
    GameCuts(g, 2, CoopWorld::GrassSync::ToSlot(third));
    const auto sent = grass.Look(g.Reader(), kMain, "HyruleField_Child", 1100);
    REQUIRE(sent.size() == 2);
    CHECK(sent[0] == second);
    CHECK(sent[1] == third);
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 1200).empty());
    // an entry whose sequence is neither i + 1 nor i + capacity is skipped
    GameCuts(g, 3, slot);
    g.Word(kEntries + 16 * 3 + 8, 99);
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 1300).empty());
    // the module says off: nothing, and the queue is learnt again after
    g.Word(kModule + 0x30, 0xb9);
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 1400).empty());
}

TEST_CASE("grass: another game's cut is made through the game's call, and not sent back") {
    FakeGame g;
    Setup(g);
    CoopWorld::GrassSync grass;
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 1000).empty());
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 3000).empty());  // settled
    proto::GrassCut theirs = Sword();
    theirs.player_number = 2;
    proto::GrassCut elsewhere = theirs;
    elsewhere.scene = "KakarikoVillage_Child";
    grass.Receive(elsewhere);  // not our scene: dropped
    grass.Receive(theirs);
    auto call = grass.Step(g, false, 0, 3010);
    REQUIRE(call);
    CHECK(call->function == kMain + 0x14c6c90);  // malloc, once
    CHECK(call->x[0] == 0x40);
    const std::uint64_t block = 0x2100009000;
    call = grass.Step(g, true, block, 3010);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopWorld::kCutFoliage);
    CHECK(call->x[0] == kModule);
    CHECK(call->x[1] == block);
    CoopWorld::GrassSync::Slot written{};
    REQUIRE(g.Read(block, written.data(), written.size()));
    CHECK(written == CoopWorld::GrassSync::ToSlot(Sword()));
    CHECK_FALSE(grass.Step(g, true, 1, 3010));  // nothing more to make
    CHECK(grass.Made() == 1);
    // the game queues the cut we asked for: it is not sent back
    GameCuts(g, 0, written);
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 3100).empty());
    // our own cut at the same place later is sent
    GameCuts(g, 1, written);
    CHECK(grass.Look(g.Reader(), kMain, "HyruleField_Child", 3200).size() == 1);
}

TEST_CASE("grass: at most eight cuts a frame, the rest the next frame") {
    FakeGame g;
    Setup(g);
    CoopWorld::GrassSync grass;
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 1000);
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 3000);
    for (int i = 0; i < 10; ++i) {
        proto::GrassCut c = Sword();
        c.position[2] += static_cast<float>(i);
        grass.Receive(c);
    }
    int calls = 0;
    auto call = grass.Step(g, false, 0, 1000);  // malloc
    for (call = grass.Step(g, true, 0x2100009000, 1000); call; call = grass.Step(g, true, 1, 1000)) {
        ++calls;
    }
    CHECK(calls == 8);
    calls = 0;
    for (call = grass.Step(g, false, 0, 1016); call; call = grass.Step(g, true, 1, 1016)) {
        ++calls;
    }
    CHECK(calls == 2);
    CHECK(grass.Made() == 10);
}

TEST_CASE("grass: cuts that come before the scene settles are made once it has") {
    FakeGame g;
    Setup(g);
    CoopWorld::GrassSync grass;
    // The server's replay can come before our walk saw the new scene.
    proto::GrassCut theirs = Sword();
    theirs.player_number = 2;
    proto::GrassCut old = theirs;
    old.scene = "KakarikoVillage_Child";
    grass.Receive(theirs);
    grass.Receive(old);
    CHECK_FALSE(grass.Step(g, false, 0, 900));  // no scene yet: nothing made
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 1000);
    CHECK_FALSE(grass.Step(g, false, 0, 1500));  // not settled yet
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 3000);
    auto call = grass.Step(g, false, 0, 3000);  // malloc
    REQUIRE(call);
    call = grass.Step(g, true, 0x2100009000, 3000);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopWorld::kCutFoliage);
    CHECK_FALSE(grass.Step(g, true, 1, 3000));  // Kakariko's was dropped
    CHECK(grass.Made() == 1);
    // the foliage scene changes under the same name: wait again
    g.Word(kHolder + 0x338, 0);
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 3100);
    g.Word(kHolder + 0x338, kFolScene);
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 3200);
    grass.Receive(theirs);
    CHECK_FALSE(grass.Step(g, false, 0, 3300));
    (void)grass.Look(g.Reader(), kMain, "HyruleField_Child", 5300);
    CHECK(grass.Step(g, false, 0, 5300));
}

// ------------------------------------------------------------ WorldSync

namespace {

using CoopWorld::WorldSync;

Seen Thing(std::uint64_t address, std::uint64_t hash, std::optional<std::int32_t> life,
           std::string name, proto::Vec3 at = {1.0f, 2.0f, 3.0f}) {
    Seen s;
    s.address = address;
    s.name = std::move(name);
    s.hash = hash;
    if (life) {
        s.life = proto::ObjectLife{*life, 1};
    }
    s.position = at;
    return s;
}

const proto::Vec3 kLink{1.0f, 2.0f, 4.0f};  // one metre from Thing's default place

WorldSync::Out Walk(WorldSync& w, std::uint64_t now, const std::vector<Seen>& seen,
                    std::optional<proto::Vec3> player = kLink, std::uint8_t self = 2,
                    const std::string& scene = kScene) {
    WorldSync::Out out;
    w.Tick(scene, self, now, seen, player, out);
    return out;
}

template <typename T>
std::vector<T> Sent(const WorldSync::Out& out) {
    std::vector<T> got;
    for (const auto& m : out.send) {
        if (const auto* t = std::get_if<T>(&m)) {
            got.push_back(*t);
        }
    }
    return got;
}

proto::WorldBreak BreakOf(std::uint64_t hash, std::uint8_t flags = 0,
                          const std::string& scene = kScene) {
    proto::WorldBreak b;
    b.player_number = 1;
    b.scene = scene;
    b.hash = hash;
    b.flags = flags;
    return b;
}

proto::WorldMove MoveOf(std::uint64_t hash, std::uint64_t time, float x, std::uint8_t player = 1) {
    proto::WorldMove v;
    v.player_number = player;
    v.scene = kScene;
    v.hash = hash;
    v.time_us = time;
    v.position = {x, 2.0f, 3.0f};
    return v;
}

proto::WorldPlace PlaceOf(std::uint64_t hash, float x) {
    proto::WorldPlace p;
    p.player_number = 1;
    p.scene = kScene;
    p.hash = hash;
    p.position = {x, 2.0f, 3.0f};
    return p;
}

const char* const kBox = "Obj_ForestTemple_MovableBox_A_01";
const char* const kTuft = "Land_kokiri_Plant_A_02_DropFixed_03";

} // namespace

// ------------------------------------------------- locked doors (docs/dungeon.md)

namespace {

const char* const kLock = "Obj_DoorChainLock_A_01";
const std::string kTemple = "WaterTemple";
const proto::Vec3 kFar{1.0f, 2.0f, 10.0f};  // seven metres from Thing's default place

std::vector<Seen> LockAt(std::uint64_t address = 0x100) { return {Thing(address, 0x11, std::nullopt, kLock)}; }

WorldSync::Out TempleWalk(WorldSync& w, std::uint64_t ms, std::vector<Seen> seen, proto::Vec3 link = kLink,
                          std::uint8_t self = 2) {
    return Walk(w, ms * kMs, seen, link, self, kTemple);
}

} // namespace

TEST_CASE("doors: a small-key lock is a kept breakable, a shop's night lock is not") {
    CHECK(CoopWorld::IsLock("Obj_DoorChainLock_A_01"));
    CHECK(CoopWorld::IsLock("Obj_DoorChainLock_A_04"));
    CHECK(CoopWorld::IsLock("Obj_SpiritTemple_DoorChainLock_A_01"));
    CHECK(CoopWorld::IsBreakable("Obj_DoorChainLock_A_02"));
    CHECK_FALSE(CoopWorld::IsLock("Obj_HrlCity_Shop_DoorChainLock_A_01"));
    CHECK_FALSE(CoopWorld::IsLock("Dm_Obj_DoorChainLock_A_01"));
    CHECK(CoopWorld::SmallKeyFlag("WaterTemple") == 0x877bdceeu);  // DungeonInfo.WaterTemple.SmallKeyNum
    CHECK(CoopWorld::SmallKeyFlag("InsideTheDekuTree") == 0x0914ba07u);
    CHECK(CoopWorld::SmallKeyFlag("KakarikoVillage") == 0u);
    // A scene with a suffix is its dungeon (rows 106/107: the lock give-back was dead there).
    CHECK(CoopWorld::SmallKeyFlag("GerudoFortress_Adult") == 0x3a28b6a4u);  // DungeonInfo.GerudoFortress.SmallKeyNum
    CHECK(CoopWorld::SmallKeyFlag("ForestTemple") == 0x90237092u);
    CHECK(CoopWorld::SmallKeyFlag("HyruleField_Child") == 0u);
}

TEST_CASE("doors: our lock opened next to Link goes out as a kept break") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt());
    TempleWalk(w, 5000, LockAt());
    TempleWalk(w, 5100, {});
    TempleWalk(w, 5200, {});
    const auto out = TempleWalk(w, 6000, {});
    const auto sent = Sent<proto::WorldBreak>(out);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == 0x11);
    CHECK(sent[0].flags == proto::world_break::kept);
    CHECK(out.key_refunds.empty());
}

TEST_CASE("doors: another player's lock stays shut here when our Link is away, and nothing is deleted on a reload") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt(), kFar);
    TempleWalk(w, 5000, LockAt(), kFar);
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    for (std::uint64_t t = 5100; t < 8000; t += 100) {
        const auto out = TempleWalk(w, t, LockAt(), kFar);
        CHECK(w.Removes().empty());  // row 73: the delete path is gone; our player opens it with a lent key
        CHECK(out.key_lends.empty());
    }
    CHECK(w.Broken(0x11));
    // Its room loads again later: still never deleted, never "restored".
    const auto out = TempleWalk(w, 30000, LockAt(0x300), kFar);
    CHECK(Sent<proto::WorldBreak>(out).empty());
    CHECK(w.Removes().empty());
}

TEST_CASE("doors: a lock at our Link's feet is not taken, a key is lent once, and opening it uses that key") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt());
    TempleWalk(w, 5000, LockAt());
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    std::vector<std::uint32_t> lent;
    std::vector<std::uint32_t> taken;
    for (std::uint64_t t = 5100; t < 9000; t += 100) {
        auto out = TempleWalk(w, t, LockAt());
        CHECK(w.Removes().empty());
        if (t < 6100) {
            CHECK(out.key_lends.empty());  // lent after a second at the lock
        }
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
        taken.insert(taken.end(), out.lend_returns.begin(), out.lend_returns.end());
    }
    CHECK(lent == std::vector<std::uint32_t>{0x877bdceeu});  // once (door-unlock: a player with no key)
    // Our player opens it: our game spends the lent key, then takes the lock.
    w.OwnCountDrop(0x877bdceeu, 9000 * kMs);
    for (std::uint64_t t = 9100; t < 12000; t += 100) {
        auto out = TempleWalk(w, t, {});
        CHECK(Sent<proto::WorldBreak>(out).empty());  // the scene has this break already
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
        taken.insert(taken.end(), out.lend_returns.begin(), out.lend_returns.end());
    }
    CHECK(lent.size() == 1);  // the spend was the lent key: nothing more goes back
    CHECK(taken.empty());
}

TEST_CASE("doors: opening a lock another player opened within the first second gives our own key back") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt());
    TempleWalk(w, 5000, LockAt());
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    TempleWalk(w, 5100, LockAt());
    TempleWalk(w, 5500, LockAt());
    w.OwnCountDrop(0x877bdceeu, 5600 * kMs);  // we had a key and were already opening it
    std::vector<std::uint32_t> back;
    std::vector<std::string> taken;
    for (std::uint64_t t = 5700; t < 9000; t += 100) {
        auto out = TempleWalk(w, t, {});
        if (t < 6400) {
            CHECK(out.key_refunds.empty());  // decided after the gone wait (0.7 s)
        }
        back.insert(back.end(), out.key_refunds.begin(), out.key_refunds.end());
        taken.insert(taken.end(), out.give_back.begin(), out.give_back.end());
    }
    CHECK(back == std::vector<std::uint32_t>{0x877bdceeu});  // once
    CHECK(taken.empty());
}

TEST_CASE("doors: a lent key not used is taken back when our Link leaves the lock, the room or the scene") {
    auto run = [](auto&& leave) {
        WorldSync w;
        TempleWalk(w, 1000, LockAt());
        TempleWalk(w, 5000, LockAt());
        w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
        std::size_t lent = 0;
        for (std::uint64_t t = 5100; t < 7000; t += 100) {
            lent += TempleWalk(w, t, LockAt()).key_lends.size();
        }
        CHECK(lent == 1);
        std::vector<std::uint32_t> taken;
        for (std::uint64_t t = 7000; t < 11000; t += 100) {
            auto out = leave(w, t);
            lent += out.key_lends.size();
            taken.insert(taken.end(), out.lend_returns.begin(), out.lend_returns.end());
        }
        CHECK(lent == 1);
        CHECK(taken == std::vector<std::uint32_t>{0x877bdceeu});  // once
    };
    // A step back (2 m) keeps the key and the lock; 4 m away (off that door) it goes back.
    {
        WorldSync w;
        TempleWalk(w, 1000, LockAt());
        TempleWalk(w, 5000, LockAt());
        w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
        for (std::uint64_t t = 5100; t < 7000; t += 100) {
            TempleWalk(w, t, LockAt());
        }
        for (std::uint64_t t = 7000; t < 9000; t += 100) {
            CHECK(TempleWalk(w, t, LockAt(), proto::Vec3{1.0f, 2.0f, 5.0f}).lend_returns.empty());
            CHECK(w.Removes().empty());
        }
        std::size_t back = 0;
        for (std::uint64_t t = 9000; t < 10000; t += 100) {
            back += TempleWalk(w, t, LockAt(), proto::Vec3{1.0f, 2.0f, 7.0f}).lend_returns.size();
        }
        CHECK(back == 1);
        CHECK(w.Removes().empty());  // the lock stays
    }
    run([](WorldSync& w, std::uint64_t t) { return TempleWalk(w, t, LockAt(), kFar); });
    // The lock leaves the walk next to our Link with no key of ours spent.
    run([](WorldSync& w, std::uint64_t t) { return TempleWalk(w, t, {}); });
    // Our Link leaves the dungeon.
    run([](WorldSync& w, std::uint64_t t) { return Walk(w, t * kMs, {}, kLink, 2, kScene); });
    // Our own take-back is never seen as a drop (the hook's LentKeys keeps it from the watcher),
    // so a held lock that goes beside us then gives nothing back.
    {
        WorldSync w;
        TempleWalk(w, 1000, LockAt());
        TempleWalk(w, 5000, LockAt());
        w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
        w.Receive(BreakOf(0x12, proto::world_break::kept, kTemple));
        for (std::uint64_t t = 5100; t < 7000; t += 100) {
            TempleWalk(w, t, LockAt());
        }
        TempleWalk(w, 7000, LockAt(), kFar);
        // Another opened lock we stand at for a moment goes (its room unloads by us).
        const auto other = Thing(0x200, 0x12, std::nullopt, kLock, kFar);
        TempleWalk(w, 7200, {other}, kFar);
        TempleWalk(w, 7300, {other}, kFar);
        std::size_t back = 0;
        for (std::uint64_t t = 7400; t < 10000; t += 100) {
            back += TempleWalk(w, t, {}, kFar).key_lends.size();
        }
        CHECK(back == 0);
    }
}

TEST_CASE("doors: the two locks of one door get one lent key, and going together give nothing more") {
    WorldSync w;
    const std::vector<Seen> pair{Thing(0x100, 0x11, std::nullopt, kLock), Thing(0x200, 0x12, std::nullopt, kLock)};
    TempleWalk(w, 1000, pair);
    TempleWalk(w, 5000, pair);
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    w.Receive(BreakOf(0x12, proto::world_break::kept, kTemple));
    std::vector<std::uint32_t> lent;
    std::vector<std::uint32_t> taken;
    for (std::uint64_t t = 5100; t < 9000; t += 100) {
        auto out = TempleWalk(w, t, pair);
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
    }
    CHECK(lent.size() == 1);
    w.OwnCountDrop(0x877bdceeu, 9000 * kMs);
    // One lock goes a walk before the other.
    for (std::uint64_t t = 9100; t < 9300; t += 100) {
        auto out = TempleWalk(w, t, {pair[1]});
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
    }
    for (std::uint64_t t = 9300; t < 14000; t += 100) {
        auto out = TempleWalk(w, t, {});
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
        taken.insert(taken.end(), out.lend_returns.begin(), out.lend_returns.end());
    }
    CHECK(lent.size() == 1);
    CHECK(taken.empty());
}

TEST_CASE("doors: by default a lock another player opened is never deleted, near or far, now or on a reload") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt(), kFar);
    TempleWalk(w, 5000, LockAt(), kFar);
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    std::size_t lent = 0;
    for (std::uint64_t t = 5100; t < 13000; t += 100) {
        lent += TempleWalk(w, t, LockAt(), kFar).key_lends.size();
        CHECK(w.Removes().empty());
    }
    CHECK(lent == 0);  // nobody at it: no key
    // The room goes and loads again: the lock is back, and stays.
    TempleWalk(w, 13000, {}, kFar);
    TempleWalk(w, 13100, {}, kFar);
    for (std::uint64_t t = 14000; t < 16000; t += 100) {
        auto out = TempleWalk(w, t, LockAt(0x300), kFar);
        CHECK(w.Removes().empty());
        CHECK(Sent<proto::WorldBreak>(out).empty());  // never "restored"
    }
    // Our Link comes to it: a key is lent.
    for (std::uint64_t t = 16000; t < 18000; t += 100) {
        lent += TempleWalk(w, t, LockAt(0x300)).key_lends.size();
    }
    CHECK(lent == 1);
    CHECK(w.Removes().empty());
}

TEST_CASE("doors: a lock is never moved by another game, nor sent as a move") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt());
    TempleWalk(w, 5000, LockAt());
    // Ours parts from its pair by 0.25 m as our Link comes near: no move goes out.
    std::size_t sent = 0;
    for (std::uint64_t t = 5100; t < 7000; t += 100) {
        auto out = TempleWalk(w, t, {Thing(0x100, 0x11, std::nullopt, kLock, {1.25f, 2.0f, 3.0f})});
        sent += Sent<proto::WorldMove>(out).size() + Sent<proto::WorldPlace>(out).size();
    }
    CHECK(sent == 0);
    // Another game's place for it (an older build sends them) is not followed.
    proto::WorldPlace p;
    p.player_number = 1;
    p.scene = kTemple;
    p.hash = 0x11;
    p.position = {9.0f, 2.0f, 3.0f};
    w.Receive(p);
    for (std::uint64_t t = 7000; t < 8000; t += 100) {
        TempleWalk(w, t, {Thing(0x100, 0x11, std::nullopt, kLock, {1.25f, 2.0f, 3.0f})});
        std::vector<CoopObjects::PoseWrite> poses;
        w.Poses(t * kMs, poses);
        CHECK(poses.empty());
    }
}

TEST_CASE("doors: at most kMaxLends keys are lent for one lock") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt());
    TempleWalk(w, 5000, LockAt());
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    std::size_t lent = 0, taken = 0;
    std::uint64_t t = 5100;
    for (int visit = 0; visit < WorldSync::kMaxLends + 3; ++visit) {
        for (int i = 0; i < 20; ++i, t += 100) {
            lent += TempleWalk(w, t, LockAt()).key_lends.size();
        }
        // Away: the lock stays (the default), the key goes back.
        for (int i = 0; i < 20; ++i, t += 100) {
            taken += TempleWalk(w, t, LockAt(), kFar).lend_returns.size();
        }
    }
    CHECK(lent == static_cast<std::size_t>(WorldSync::kMaxLends));
    CHECK(taken == lent);

    // fix-small-key-edges-0143: away from the lock kLendResetUs, the 9th approach gets a key again (no door
    // left shut for the rest of the dungeon).
    for (std::uint64_t end = t + WorldSync::kLendResetUs / kMs + 500; t < end; t += 500) {
        TempleWalk(w, t, LockAt(), kFar);
    }
    std::size_t again = 0;
    for (int i = 0; i < 20; ++i, t += 100) {
        again += TempleWalk(w, t, LockAt()).key_lends.size();
    }
    CHECK(again == 1);
}

TEST_CASE("doors: a held lock that goes with no key of ours spent, or with the area, gives nothing back") {
    {
        // Gone next to our Link, but our count never dropped (we warped, died, or
        // only another's spend came in).
        WorldSync w;
        TempleWalk(w, 1000, LockAt());
        TempleWalk(w, 5000, LockAt());
        w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
        TempleWalk(w, 5100, LockAt());
        for (std::uint64_t t = 5200; t < 8000; t += 100) {
            CHECK(TempleWalk(w, t, {}).key_refunds.empty());
        }
    }
    {
        // The room unloads as we leave by a door beside it: four far things go too.
        WorldSync w;
        const char* pot = "Obj_Pot_A_01";
        std::vector<Seen> room = LockAt();
        for (std::uint64_t i = 0; i < 4; ++i) {
            room.push_back(Thing(0x200 + i, 0x21 + i, 1, pot, {1.0f, 2.0f, 30.0f + i}));
        }
        TempleWalk(w, 1000, room);
        TempleWalk(w, 5000, room);
        w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
        TempleWalk(w, 5100, room);
        w.OwnCountDrop(0x877bdceeu, 5100 * kMs);  // a key we spent on another door
        for (std::uint64_t t = 5200; t < 8000; t += 100) {
            CHECK(TempleWalk(w, t, {}).key_refunds.empty());
        }
    }
}

TEST_CASE("doors: our own lock's key cannot also pay for a held lock beside it") {
    // B holds lock Y (another player opened it) and opens its own lock X next to it.
    WorldSync w;
    const auto x = Thing(0x100, 0x11, std::nullopt, kLock);
    const auto y = Thing(0x200, 0x12, std::nullopt, kLock, {1.0f, 2.0f, 4.5f});
    TempleWalk(w, 1000, {x, y});
    TempleWalk(w, 5000, {x, y});
    w.Receive(BreakOf(0x12, proto::world_break::kept, kTemple));
    TempleWalk(w, 5100, {x, y});
    w.OwnCountDrop(0x877bdceeu, 6000 * kMs);  // the key spent on X
    std::size_t sent = 0;
    std::vector<std::uint32_t> back;
    for (std::uint64_t t = 6100; t < 8000; t += 100) {
        auto out = TempleWalk(w, t, {y});
        sent += Sent<proto::WorldBreak>(out).size();
        back.insert(back.end(), out.key_lends.begin(), out.key_lends.end());
    }
    CHECK(sent == 1);  // X went out, kept
    CHECK(back.size() == 1);  // the key lent for Y, at which B stands
    // Y now leaves next to our Link (B leaves by a door): no key of ours is left for it,
    // so the lent key was not used on it and goes back.
    std::size_t taken = 0;
    for (std::uint64_t t = 8000; t < 11000; t += 100) {
        auto out = TempleWalk(w, t, {});
        back.insert(back.end(), out.key_lends.begin(), out.key_lends.end());
        taken += out.lend_returns.size();
    }
    CHECK(back.size() == 1);
    CHECK(taken == 1);
}

TEST_CASE("doors: a host save load forgets the kept locks, which come back with their rooms") {
    WorldSync w;
    TempleWalk(w, 1000, LockAt(), kFar);
    TempleWalk(w, 5000, LockAt(), kFar);
    w.Receive(BreakOf(0x11, proto::world_break::kept, kTemple));
    TempleWalk(w, 5100, LockAt(), kFar);
    CHECK(w.Broken(0x11));
    w.ForgetKept();
    CHECK_FALSE(w.Broken(0x11));
    CHECK(w.Removes().empty());
    TempleWalk(w, 5700, {}, kFar);
    TempleWalk(w, 5800, {}, kFar);
    TempleWalk(w, 30000, LockAt(0x300), kFar);
    CHECK(w.Removes().empty());
    CHECK_FALSE(w.Broken(0x11));
}

// Row 73 phase 2 (reports/design-locked-door.md): a locked door's open Bool from another game makes the kept break
// record of a lock already in our walk (DoorOpenedElsewhere), so our Link gets a key lent there with no WORLD_BREAK
// in the session's memory (a new session, the join snapshot, a host save load).
namespace {

// The Well door 15964434394101837654's Bool and its first lock (tools/puppet_pack/lock_doors.py).
std::uint64_t WellLock() {
    const auto locks = CoopDungeon::LocksOfDoorFlag(0xdca8147au);
    REQUIRE(locks.size() == 2);
    return locks[0].lock;
}

std::vector<std::uint32_t> LendsAtLock(WorldSync& w, std::uint64_t from_ms, std::uint64_t to_ms,
                                       const std::vector<Seen>& seen) {
    std::vector<std::uint32_t> lent;
    for (std::uint64_t t = from_ms; t < to_ms; t += 100) {
        const auto out = TempleWalk(w, t, seen);
        CHECK(w.Removes().empty());
        lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
    }
    return lent;
}

} // namespace

TEST_CASE("doors: a door Bool from another game (live, join or a host save load) lends a key at a loaded lock") {
    const std::uint64_t lock = WellLock();
    const std::vector<Seen> at{Thing(0x100, lock, std::nullopt, kLock)};
    // The three kinds of FlagWatcher::Received take the one path (CoopObjects::LockDoorFlagReceived queues every kind).
    for (const char* kind : {"live", "join", "reset"}) {
        CAPTURE(kind);
        WorldSync w;
        TempleWalk(w, 1000, at);
        TempleWalk(w, 5000, at);
        if (std::string_view(kind) == "reset") {
            // A host save load: the session's kept break goes (ForgetKept), then the save's Bool re-makes it.
            w.Receive(BreakOf(lock, proto::world_break::kept, kTemple));
            TempleWalk(w, 5050, at, kFar);
            REQUIRE(w.Broken(lock));
            w.ForgetKept();
            REQUIRE_FALSE(w.Broken(lock));
        }
        CHECK_FALSE(w.Broken(lock));
        w.DoorOpenedElsewhere(lock, 1, 5100 * kMs);
        CHECK(w.Broken(lock));
        const auto first = TempleWalk(w, 5100, at);
        bool told = false;
        for (const auto& n : first.notes) {
            told = told || n.find("open Bool came from another game (player 1)") != std::string::npos;
        }
        CHECK(told);
        const auto lent = LendsAtLock(w, 5200, 9000, at);
        CHECK(lent == std::vector<std::uint32_t>{0x877bdceeu});  // once, after a second at the lock
    }
}

TEST_CASE("doors: a door Bool for a lock with a record already, not loaded, or opened by us makes nothing") {
    const std::uint64_t lock = WellLock();
    const std::vector<Seen> at{Thing(0x100, lock, std::nullopt, kLock)};
    SUBCASE("their WORLD_BREAK came first: one record, one lend") {
        WorldSync w;
        TempleWalk(w, 1000, at);
        TempleWalk(w, 5000, at);
        w.Receive(BreakOf(lock, proto::world_break::kept, kTemple));
        TempleWalk(w, 5050, at);
        w.DoorOpenedElsewhere(lock, 1, 5100 * kMs);
        const auto out = TempleWalk(w, 5100, at);
        for (const auto& n : out.notes) {
            CHECK(n.find("open Bool") == std::string::npos);
        }
        CHECK(LendsAtLock(w, 5200, 9000, at).size() == 1);
    }
    SUBCASE("the lock is not in our walk: it reads the Bool at its room's load") {
        WorldSync w;
        TempleWalk(w, 1000, LockAt());  // another lock (0x11) is loaded
        w.DoorOpenedElsewhere(lock, 1, 1100 * kMs);
        CHECK_FALSE(w.Broken(lock));
        CHECK_FALSE(w.Broken(0x11));
    }
    SUBCASE("our own open (a local break): nothing lent") {
        WorldSync w;
        TempleWalk(w, 1000, at);
        TempleWalk(w, 5000, at);
        TempleWalk(w, 5100, {});
        TempleWalk(w, 5200, {});
        TempleWalk(w, 6000, {});
        REQUIRE(w.Broken(lock));  // our kept break went out
        w.DoorOpenedElsewhere(lock, 1, 6100 * kMs);
        std::vector<std::uint32_t> lent;
        for (std::uint64_t t = 6100; t < 9000; t += 100) {
            const auto out = TempleWalk(w, t, {});
            lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
        }
        CHECK(lent.empty());
    }
    SUBCASE("the Bool is our own player's (from == self): nothing") {
        WorldSync w;
        TempleWalk(w, 1000, at);
        TempleWalk(w, 5000, at);
        w.DoorOpenedElsewhere(lock, 2, 5100 * kMs);  // TempleWalk's self is 2
        CHECK_FALSE(w.Broken(lock));
        CHECK(LendsAtLock(w, 5100, 8000, at).empty());
    }
}

TEST_CASE("doors: Ganondorf's chain lock is each player's own, the other boss locks are the group's") {
    // Obj_DoorChainLock_A_02 13270606936311844433: his door lets a player in by the chain's own event only.
    constexpr std::uint64_t kOwn = 13270606936311844433ull;
    constexpr std::uint64_t kOwnRush = 7934496846596328412ull;  // the same door in the boss rush
    constexpr std::uint64_t kGroup = 2416674380212775721ull;  // the Dream World's boss door
    const auto at = [](std::uint64_t lock) {
        return std::vector<Seen>{Thing(0x100, lock, std::nullopt, "Obj_DoorChainLock_A_02")};
    };
    for (const std::uint64_t lock : {kOwn, kOwnRush, kGroup}) {
        CAPTURE(lock);
        const bool shared = lock == kGroup;
        // Opened here: only the group's goes out.
        WorldSync opener;
        TempleWalk(opener, 1000, at(lock));
        TempleWalk(opener, 5000, at(lock));
        std::size_t sent = 0;
        for (std::uint64_t t = 5100; t < 8000; t += 100) sent += TempleWalk(opener, t, {}).send.size();
        CHECK(sent == (shared ? 1u : 0u));
        // Opened elsewhere (an older game still sends it): no record here for ours.
        WorldSync other;
        TempleWalk(other, 1000, at(lock));
        other.Receive(BreakOf(lock, proto::world_break::kept, kTemple));
        TempleWalk(other, 1100, at(lock));
        CHECK(other.Broken(lock) == shared);
        WorldSync by_bool;
        TempleWalk(by_bool, 1000, at(lock));
        by_bool.DoorOpenedElsewhere(lock, 1, 1100 * kMs);
        CHECK(by_bool.Broken(lock) == shared);
    }
}

TEST_CASE("doors: a boss lock opened elsewhere is never lent a small key") {
    // Obj_DoorChainLock_A_02 2416674380212775721, the Dream World boss door 0xddd94d9d (lock_doors.py): it opens on the
    // boss key and spends no small key, so a lent one was only taken back again.
    constexpr std::uint64_t kBossLock = 2416674380212775721ull;
    const CoopDungeon::LockDoor* door = CoopDungeon::LockDoorOf(kBossLock);
    REQUIRE(door != nullptr);
    REQUIRE(door->boss);
    const std::vector<Seen> at{Thing(0x100, kBossLock, std::nullopt, "Obj_DoorChainLock_A_02")};
    for (const bool by_bool : {false, true}) {
        CAPTURE(by_bool);
        WorldSync w;
        TempleWalk(w, 1000, at);
        TempleWalk(w, 5000, at);
        if (by_bool) {
            w.DoorOpenedElsewhere(kBossLock, 1, 5100 * kMs);
        } else {
            w.Receive(BreakOf(kBossLock, proto::world_break::kept, kTemple));
        }
        std::vector<std::uint32_t> lent, back;
        for (std::uint64_t t = 5100; t < 12000; t += 100) {
            const auto out = TempleWalk(w, t, at);
            CHECK(w.Removes().empty());
            lent.insert(lent.end(), out.key_lends.begin(), out.key_lends.end());
            back.insert(back.end(), out.lend_returns.begin(), out.lend_returns.end());
        }
        CHECK(w.Broken(kBossLock));
        CHECK(lent.empty());  // the small key count does not flicker
        CHECK(back.empty());
    }
}

TEST_CASE("doors: both opened the lock at once: the higher player number gives its key back") {
    for (const std::uint8_t self : {std::uint8_t{1}, std::uint8_t{3}}) {
        WorldSync w;
        TempleWalk(w, 1000, LockAt(), kLink, self);
        TempleWalk(w, 5000, LockAt(), kLink, self);
        TempleWalk(w, 5100, {}, kLink, self);
        TempleWalk(w, 5200, {}, kLink, self);
        REQUIRE(Sent<proto::WorldBreak>(TempleWalk(w, 6000, {}, kLink, self)).size() == 1);
        w.OwnCountDrop(0x877bdceeu, 5000 * kMs);  // our player spent the key on it
        auto other = BreakOf(0x11, proto::world_break::kept, kTemple);
        other.player_number = 2;
        w.Receive(other);
        const auto out = TempleWalk(w, 6100, {}, kLink, self);
        if (self == 3) {
            CHECK(out.key_refunds == std::vector<std::uint32_t>{0x877bdceeu});
        } else {
            CHECK(out.key_refunds.empty());
        }
        w.Receive(other);  // told twice: still one key
        CHECK(TempleWalk(w, 6200, {}, kLink, self).key_refunds.empty());
    }
}

TEST_CASE("world: movables, grass actors and the new breakables by name") {
    for (const char* name : {"Obj_MovableBox_A_01", "Obj_ForestTemple_MovableBox_A_03",
                             "Obj_LonLonRanch_MovableBox_A_01", "Obj_SliderBox_A_01",
                             "Obj_AmosStatue_A_01", "Obj_Goron_Statue_A_01", "Obj_Kokiri_RollingRock_A_01",
                             "Obj_RollingRock_A_05",
                             "Obj_Firetemple_RollingRock_A_01", "Obj_Tombstone_A_01",
                             "Obj_Graveyard_Tombstone_A_01", "Obj_Graveyard_Tombstone_A_02"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsMovable(name));
        CHECK_FALSE(CoopWorld::IsBreakable(name));
    }
    for (const char* name : {"Obj_MovableBox_BasePosAnchor", "Obj_Pot_A_01", "Obj_Deku_MoveFloor_A_01",
                             "Enemy_MovableBox_A_01", "Land_Kokiri_RollingRockArea_A_01",
                             "FldObj_AirWall_RollingRock", "RollingRockSpawnActor_DeathMountainTrail",
                             "Obj_Graveyard_Tombstone_A_03", "Land_Graveyard_TombstoneBase_A_01"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopWorld::IsMovable(name));
    }
    CHECK(CoopWorld::IsRoller("Obj_Kokiri_RollingRock_A_01"));
    CHECK_FALSE(CoopWorld::IsRoller("Obj_MovableBox_A_01"));
    CHECK_FALSE(CoopWorld::IsPushBlock("Obj_Kokiri_RollingRock_A_01"));
    CHECK(CoopWorld::IsGravestone("Obj_Tombstone_A_01"));
    CHECK_FALSE(CoopWorld::IsPushBlock("Obj_Tombstone_A_01"));  // moved and placed, no rest-word fix
    CHECK(CoopWorld::IsBreakable("Obj_Zora_GuidePost_A_01"));
    CHECK(CoopWorld::IsBreakable("Obj_RedIce_A_01"));
    CHECK(CoopWorld::IsGrassActor(kTuft));
    CHECK(CoopWorld::IsGrassActor("Obj_Plant_Grass_A_01"));
    CHECK_FALSE(CoopWorld::IsGrassActor("Obj_Pot_A_01"));
}

TEST_CASE("world: a pot broken here is sent once and left to the game") {
    WorldSync w;
    CHECK(Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")}).send.empty());
    const auto out = Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_01")});
    const auto sent = Sent<proto::WorldBreak>(out);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == 0x11);
    CHECK(sent[0].scene == kScene);
    CHECK(sent[0].flags == 0);
    CHECK(sent[0].player_number == 0);
    CHECK(w.Broken(0x11));
    // Its pieces lie there for ten seconds: nothing more is sent, nothing deleted.
    for (std::uint64_t t = 1200; t < 12000; t += 100) {
        const auto later = Walk(w, t * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_01")});
        CHECK(later.send.empty());
        CHECK(later.lives.empty());
    }
    CHECK(w.Removes().empty());
    // No placement hash: not ours to share.
    WorldSync other;
    Walk(other, 1000 * kMs, {Thing(0x100, 0, 1, "Obj_Pot_A_01")});
    CHECK(Walk(other, 1100 * kMs, {Thing(0x100, 0, 0, "Obj_Pot_A_01")}).send.empty());
    CHECK(other.Count() == 0);
}

TEST_CASE("world: a crate whose life can no longer be read was broken") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 5, "Obj_BrokenBox_A_01")});
    const auto out = Walk(w, 1100 * kMs, {Thing(0x100, 0x11, std::nullopt, "Obj_BrokenBox_A_01")});
    CHECK(Sent<proto::WorldBreak>(out).size() == 1);
}

TEST_CASE("world: another player's break takes our copy's life, then the copy if it stays") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01"), Thing(0x200, 0x22, 5, "Obj_BrokenBox_A_01")});
    Walk(w, 5000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01"), Thing(0x200, 0x22, 5, "Obj_BrokenBox_A_01")});
    w.Receive(BreakOf(0x11));
    w.Receive(BreakOf(0x22));
    auto out = Walk(w, 5100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01"), Thing(0x200, 0x22, 5, "Obj_BrokenBox_A_01")});
    REQUIRE(out.lives.size() == 2);
    CHECK(out.lives[0].address == 0x100);
    CHECK(out.lives[0].life == 0);
    CHECK(out.lives[0].hurt == 0);
    CHECK(out.send.empty());  // not our break: nothing goes back
    // The pot takes it (life 0, pieces); the crate's life came back.
    for (std::uint64_t t = 5200; t < 11000; t += 100) {
        out = Walk(w, t * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_01"), Thing(0x200, 0x22, 5, "Obj_BrokenBox_A_01")});
        CHECK(out.send.empty());
        CHECK(out.lives.empty());
        CHECK(w.Removes().empty());
    }
    Walk(w, 11100 * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_01"), Thing(0x200, 0x22, 5, "Obj_BrokenBox_A_01")});
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x200});
}

TEST_CASE("world: another player's break of a seed's one-time pot deletes ours, no second drop (row 219)") {
    CoopPickups::OneTime list;
    list.holders = {0x11};
    CoopPickups::SetOneTime(list);
    WorldSync w;
    const auto both = [] {
        return std::vector<Seen>{Thing(0x100, 0x11, 1, "Obj_Pot_A_01"), Thing(0x200, 0x22, 1, "Obj_Pot_A_01")};
    };
    Walk(w, 1000 * kMs, both());
    Walk(w, 5000 * kMs, both());
    w.Receive(BreakOf(0x11));
    w.Receive(BreakOf(0x22));
    const auto out = Walk(w, 5100 * kMs, both());
    // The seed's pot is not broken here (its life 0 would drop the item again): deleted. A plain pot as before.
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].address == 0x200);
    CHECK(out.send.empty());
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
    CoopPickups::SetOneTime({});
}

TEST_CASE("world: a grass tuft cut by another player is deleted when life 0 leaves it standing") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, kTuft)});
    Walk(w, 5000 * kMs, {Thing(0x100, 0x11, 1, kTuft)});
    w.Receive(BreakOf(0x11));
    CHECK(Walk(w, 5100 * kMs, {Thing(0x100, 0x11, 1, kTuft)}).lives.size() == 1);
    Walk(w, 5300 * kMs, {Thing(0x100, 0x11, 0, kTuft)});
    CHECK(w.Removes().empty());
    Walk(w, 5500 * kMs, {Thing(0x100, 0x11, 0, kTuft)});
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
}

TEST_CASE("world: a thing ending by its own end is not broken, deleted or moved a second time (issue 177)") {
    WorldSync w;
    const char* ice = "Obj_RedIce_A_01";
    const char* floor = "Obj_InsideTheDekuTree_FallingFloor_A_01";
    const auto walk = [&](std::uint64_t ms, float y) {
        return Walk(w, ms * kMs, {Thing(0x100, 0x11, std::nullopt, ice),
                                  Thing(0x200, 0x12, std::nullopt, floor, {2.0f, y, 3.0f})});
    };
    walk(1000, 2.0f);
    walk(5000, 2.0f);
    w.SetEnding({0x100, 0x200});
    w.Receive(BreakOf(0x11));
    std::size_t sent = 0;
    for (std::uint64_t t = 5100; t < 7000; t += 100) {  // it falls here, by its own AI
        const auto out = walk(t, 2.0f - static_cast<float>(t - 5000) * 0.01f);
        sent += Sent<proto::WorldMove>(out).size() + Sent<proto::WorldPlace>(out).size();
        CHECK(w.Removes().empty());  // red ice has no life: deleted 0.4 s after the break before
    }
    CHECK(sent == 0);
    // Not ended by itself after all: the break is made as before.
    w.SetEnding({});
    for (std::uint64_t t = 7000; t < 7700; t += 100) walk(t, -18.0f);
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
}

TEST_CASE("world: life 0 read just before the other player's break is their break") {
    // The enemy sharing wrote life 0 into our tuft first; WORLD_BREAK came a walk later.
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, kTuft)});
    Walk(w, 5000 * kMs, {Thing(0x100, 0x11, 1, kTuft)});
    CHECK(Sent<proto::WorldBreak>(Walk(w, 5100 * kMs, {Thing(0x100, 0x11, 0, kTuft)})).size() == 1);
    w.Receive(BreakOf(0x11));
    Walk(w, 5200 * kMs, {Thing(0x100, 0x11, 0, kTuft)});
    Walk(w, 5700 * kMs, {Thing(0x100, 0x11, 0, kTuft)});
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
}

TEST_CASE("world: a copy first seen after the break is deleted quietly") {
    WorldSync w;
    Walk(w, 1000 * kMs, {});
    w.Receive(BreakOf(0x11));
    Walk(w, 2000 * kMs, {});
    // The area loads a minute later, the pot whole in this game.
    const auto out = Walk(w, 60000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    CHECK(out.lives.empty());
    CHECK(out.send.empty());
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
    // The delete takes it; it does not count as put back when the area loads again.
    Walk(w, 60100 * kMs, {});
    Walk(w, 60200 * kMs, {});
    const auto again = Walk(w, 70000 * kMs, {Thing(0x300, 0x11, 1, "Obj_Pot_A_01")});
    CHECK(Sent<proto::WorldBreak>(again).size() == 1);
    CHECK(Sent<proto::WorldBreak>(again)[0].flags == proto::world_break::restored);
}

TEST_CASE("world: the server's replay for the scene we are entering is kept") {
    WorldSync w;
    Walk(w, 1000 * kMs, {}, kLink, 2, "Market");
    w.Receive(BreakOf(0x11));              // for kScene, while our walk still says Market
    w.Receive(BreakOf(0x33, 0, "Graveyard"));
    Walk(w, 1100 * kMs, {}, kLink, 2, "Market");
    CHECK_FALSE(w.Broken(0x11));
    Walk(w, 3000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    CHECK(w.Broken(0x11));
    CHECK_FALSE(w.Broken(0x33));
    CHECK(w.Removes() == std::vector<std::uint64_t>{0x100});
    // A new scene forgets the old one's breaks.
    Walk(w, 9000 * kMs, {}, kLink, 2, "Market");
    CHECK_FALSE(w.Broken(0x11));
}

TEST_CASE("world: a rock thrown and gone next to Link was broken, an unloaded one was not") {
    const char* rock = "Obj_LiftRock_A_01";
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, rock), Thing(0x200, 0x22, 1, rock, {1.0f, 2.0f, 30.0f})});
    // Carried five metres, then gone (two walks), six metres from Link.
    Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 1, rock, {1.0f, 2.0f, 10.0f}), Thing(0x200, 0x22, 1, rock, {1.0f, 2.0f, 30.0f})});
    std::vector<Seen> rest{Thing(0x200, 0x22, 1, rock, {1.0f, 2.0f, 30.0f})};
    CHECK(Walk(w, 1200 * kMs, rest).send.empty());
    CHECK(Walk(w, 1300 * kMs, rest).send.empty());
    CHECK(Walk(w, 1900 * kMs, rest).send.empty());  // held
    const auto out = Walk(w, 2100 * kMs, rest);
    REQUIRE(Sent<proto::WorldBreak>(out).size() == 1);
    CHECK(Sent<proto::WorldBreak>(out)[0].hash == 0x11);
    // The far rock leaves: unloaded, nothing sent.
    for (std::uint64_t t = 2200; t < 4000; t += 100) {
        CHECK(Sent<proto::WorldBreak>(Walk(w, t * kMs, {})).empty());
    }
    CHECK_FALSE(w.Broken(0x22));
}

TEST_CASE("world: our copy of a rock another player throws breaks here: the thrower's game says it (fix-rock-midair-0140)") {
    // Owner 12-10: thrown rocks broke in mid air. The other game's stand-in dropped its copy, which landed and broke
    // at once; that break was sent and deleted the thrower's rock while it still flew.
    const char* rock = "Obj_LiftRock_A_01";
    for (const bool life_zero : {false, true}) {
        CAPTURE(life_zero);
        WorldSync w;
        Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, rock)});
        w.Receive(MoveOf(0x11, 1050 * kMs, 1.5f));
        Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 1, rock, {1.5f, 2.0f, 3.0f})});
        w.Receive(MoveOf(0x11, 1150 * kMs, 2.0f));
        Walk(w, 1200 * kMs, {Thing(0x100, 0x11, 1, rock, {2.0f, 2.0f, 3.0f})});
        CHECK(w.MoverOf(0x11) == 1);
        CHECK_FALSE(w.MovesHere(0x100));
        std::size_t breaks = 0;
        if (life_zero) {
            breaks += Sent<proto::WorldBreak>(Walk(w, 1250 * kMs, {Thing(0x100, 0x11, 0, rock, {2.0f, 2.0f, 3.0f})})).size();
        }
        for (std::uint64_t t = 1300; t < 2600; t += 100) {
            breaks += Sent<proto::WorldBreak>(Walk(w, t * kMs, {})).size();
        }
        CHECK(breaks == 0);
        CHECK_FALSE(w.Broken(0x11));
        // The thrower's own break, when its rock lands, is the one that counts: our held break is dropped.
        w.Receive(BreakOf(0x11));
        Walk(w, 2700 * kMs, {});
        CHECK(w.Broken(0x11));
        for (std::uint64_t t = 2800; t < 5000; t += 100) {
            breaks += Sent<proto::WorldBreak>(Walk(w, t * kMs, {})).size();
        }
        CHECK(breaks == 0);
    }
    // A rock our own Link carries is ours: another game's life is not written into it (MovesHere).
    WorldSync own;
    Walk(own, 1000 * kMs, {Thing(0x100, 0x11, 1, rock)});
    Walk(own, 1100 * kMs, {Thing(0x100, 0x11, 1, rock, {1.5f, 2.0f, 3.5f})});
    CHECK(own.MovesHere(0x100));
    CHECK_FALSE(own.MovesHere(0x200));
    // And a rock nobody else moves still breaks here as before (the test above this one).
}

TEST_CASE("world: a copy the stand-in dropped while the mover put it down whole sends no break (fix-rock-midair-0140)") {
    const char* rock = "Obj_LiftRock_A_01";
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, rock)});
    w.Receive(MoveOf(0x11, 1050 * kMs, 1.5f));
    Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 1, rock, {1.5f, 2.0f, 3.0f})});
    w.Receive(MoveOf(0x11, 1150 * kMs, 2.0f));
    Walk(w, 1200 * kMs, {Thing(0x100, 0x11, 1, rock, {2.0f, 2.0f, 3.0f})});
    std::size_t breaks =
        Sent<proto::WorldBreak>(Walk(w, 1250 * kMs, {Thing(0x100, 0x11, 0, rock, {2.0f, 2.0f, 3.0f})})).size();
    w.Receive(PlaceOf(0x11, 2.0f));  // the mover set it down whole
    for (std::uint64_t t = 1300; t < 5000; t += 100) {
        breaks += Sent<proto::WorldBreak>(Walk(w, t * kMs, {Thing(0x100, 0x11, 0, rock, {2.0f, 2.0f, 3.0f})})).size();
    }
    CHECK(breaks == 0);
    CHECK_FALSE(w.Broken(0x11));
}

TEST_CASE("world: a real hit on a copy another player moved is sent once the mover stopped (fix-rock-midair-0140)") {
    const char* pot = "Obj_Pot_A_01";
    for (const bool placed : {false, true}) {
        CAPTURE(placed);
        WorldSync w;
        Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, pot)});
        w.Receive(MoveOf(0x11, 1050 * kMs, 1.5f));
        Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 1, pot, {1.5f, 2.0f, 3.0f})});
        w.Receive(MoveOf(0x11, 1150 * kMs, 2.0f));
        Walk(w, 1200 * kMs, {Thing(0x100, 0x11, 1, pot, {2.0f, 2.0f, 3.0f})});
        if (placed) {
            w.Receive(PlaceOf(0x11, 2.0f));  // set down before our hit: no news after it
        }
        Walk(w, 1300 * kMs, {Thing(0x100, 0x11, 1, pot, {2.0f, 2.0f, 3.0f})});
        // Our player hits it 0.2 s after the last live move: held, not lost.
        std::size_t early = Sent<proto::WorldBreak>(Walk(w, 1400 * kMs, {Thing(0x100, 0x11, 0, pot, {2.0f, 2.0f, 3.0f})})).size();
        std::size_t breaks = 0;
        std::uint64_t sent_at = 0;
        for (std::uint64_t t = 1500; t < 5000; t += 100) {
            const std::size_t n = Sent<proto::WorldBreak>(Walk(w, t * kMs, {Thing(0x100, 0x11, 0, pot, {2.0f, 2.0f, 3.0f})})).size();
            if (n != 0 && sent_at == 0) {
                sent_at = t;
            }
            breaks += n;
        }
        CHECK(early == 0);
        CHECK(breaks == 1);
        CHECK(sent_at >= 2900);  // the quiet window from our break
        CHECK(w.Broken(0x11));
    }
    // Review (a): a pot another player only put down (a rest place, no live moves) breaks here at once.
    WorldSync set;
    Walk(set, 1000 * kMs, {Thing(0x100, 0x11, 1, pot)});
    set.Receive(PlaceOf(0x11, 2.0f));
    Walk(set, 1100 * kMs, {Thing(0x100, 0x11, 1, pot)});
    CHECK(Sent<proto::WorldBreak>(Walk(set, 1500 * kMs, {Thing(0x100, 0x11, 0, pot, {2.0f, 2.0f, 3.0f})})).size() == 1);
    // Solo: nobody else moves it: sent in the same walk, as before.
    WorldSync solo;
    Walk(solo, 1000 * kMs, {Thing(0x100, 0x11, 1, pot)});
    CHECK(Sent<proto::WorldBreak>(Walk(solo, 1100 * kMs, {Thing(0x100, 0x11, 0, pot)})).size() == 1);
}

TEST_CASE("world: pots that leave with their whole area were not broken") {
    WorldSync w;
    std::vector<Seen> room;
    for (std::uint64_t i = 0; i < 6; ++i) {
        // Two by the door next to Link, four across the room.
        room.push_back(Thing(0x100 * (i + 1), 0x10 + i, 1, "Obj_Pot_A_01",
                             {1.0f, 2.0f, i < 2 ? 3.0f : 20.0f + static_cast<float>(i)}));
    }
    Walk(w, 1000 * kMs, room);
    for (std::uint64_t t = 1100; t < 4000; t += 100) {
        CHECK(Walk(w, t * kMs, {}).send.empty());
    }
    // And with no Link in the walk (the scene is going) nothing is a break either.
    WorldSync v;
    Walk(v, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    for (std::uint64_t t = 1100; t < 4000; t += 100) {
        CHECK(Walk(v, t * kMs, {}, std::nullopt).send.empty());
    }
}

TEST_CASE("world: a pot the game puts back after we saw it break is whole for everyone again") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_02_Respawn")});
    CHECK(Sent<proto::WorldBreak>(Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_02_Respawn")})).size() == 1);
    Walk(w, 1200 * kMs, {});
    Walk(w, 1300 * kMs, {});
    const auto out = Walk(w, 9000 * kMs, {Thing(0x400, 0x11, 1, "Obj_Pot_A_02_Respawn")});
    REQUIRE(Sent<proto::WorldBreak>(out).size() == 1);
    CHECK(Sent<proto::WorldBreak>(out)[0].flags == proto::world_break::restored);
    CHECK_FALSE(w.Broken(0x11));
    CHECK(w.Removes().empty());
    // The other game hears it and lets its own one be.
    WorldSync b;
    Walk(b, 1000 * kMs, {});
    b.Receive(BreakOf(0x11));
    Walk(b, 1100 * kMs, {});
    b.Receive(BreakOf(0x11, proto::world_break::restored));
    Walk(b, 9100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_02_Respawn")});
    CHECK(b.Removes().empty());
}

TEST_CASE("world: a block pushed next to our Link is sent while it moves, then where it rests") {
    WorldSync w;
    CHECK(Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}).send.empty());
    CHECK(w.Places(0x100));
    auto out = Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})});
    REQUIRE(Sent<proto::WorldMove>(out).size() == 1);
    CHECK(Sent<proto::WorldMove>(out)[0].hash == 0x50);
    CHECK(Sent<proto::WorldMove>(out)[0].time_us == 1100 * kMs);
    CHECK(Sent<proto::WorldMove>(out)[0].position[0] == doctest::Approx(1.2f));
    CHECK(Sent<proto::WorldMove>(out)[0].flags == proto::world_move::carried);  // within 1.5 m
    CHECK(w.MoverOf(0x50) == 2);
    out = Walk(w, 1200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})});
    CHECK(Sent<proto::WorldMove>(out).size() == 1);
    for (std::uint64_t t = 1300; t < 1600; t += 100) {  // still: nothing new to say
        CHECK(Walk(w, t * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}).send.empty());
    }
    out = Walk(w, 1600 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})});
    REQUIRE(Sent<proto::WorldPlace>(out).size() == 1);
    CHECK(Sent<proto::WorldPlace>(out)[0].position[0] == doctest::Approx(1.4f));
    CHECK(w.MoverOf(0x50) == 0);
    CHECK(Walk(w, 1700 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}).send.empty());
    // Every message is one the codec takes.
    for (const auto& m : out.send) {
        CHECK(proto::encode(m).has_value());
    }
}

TEST_CASE("world: a block that moves here with no Link of ours at it is not ours to send (build-sync-world-0144 P3)") {
    // The pusher's game owns a pushed block: 6 m across is inside the 15 m mover reach, but no push of ours.
    WorldSync w;
    const proto::Vec3 across{1.0f, 2.0f, 9.0f};
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, across);
    auto out = Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}, across);
    CHECK(out.send.empty());
    CHECK(w.MoverOf(0x50) == 0);
    bool said = false;
    for (const auto& n : out.notes) said = said || n.find("not a push of ours") != std::string::npos;
    CHECK(said);
    // It rests here as it is: still no claim, no place sent, and the line is not said again at once.
    for (std::uint64_t t = 1200; t < 2500; t += 100) {
        out = Walk(w, t * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}, across);
        CHECK(out.send.empty());
        CHECK(out.notes.empty());
    }
    // Our Link comes to it and pushes it: ours from there (from the place it rests at now, not 40 cm on).
    out = Walk(w, 2600 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.6f, 2.0f, 3.0f})},
               proto::Vec3{1.6f, 2.0f, 4.0f});
    REQUIRE(Sent<proto::WorldMove>(out).size() == 1);
    CHECK(Sent<proto::WorldMove>(out)[0].position[0] == doctest::Approx(1.6f));
    // An Armos statue and a grave are pushed by Link too; a roller and a pot are not this rule's.
    CHECK(CoopWorld::IsPushedByLink("Obj_AmosStatue_A_01"));
    CHECK(CoopWorld::IsPushedByLink("Obj_Tombstone_A_01"));
    CHECK_FALSE(CoopWorld::IsPushedByLink("Obj_DodongoCave_RollingRock_A_01"));
    CHECK_FALSE(CoopWorld::IsPushedByLink("Obj_Pot_A_01"));
}

TEST_CASE("world: an object that moves far from our Link is not ours to send") {
    WorldSync w;
    const proto::Vec3 far_link{100.0f, 2.0f, 3.0f};
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, far_link);
    for (std::uint64_t t = 1100; t < 2000; t += 100) {
        const float x = 1.0f + static_cast<float>(t - 1000) / 1000.0f;
        CHECK(Walk(w, t * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {x, 2.0f, 3.0f})}, far_link).send.empty());
    }
    // A pot that only settles a few centimetres is not being moved.
    WorldSync v;
    Walk(v, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    CHECK(Walk(v, 1100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01", {1.0f, 1.9f, 3.0f})}).send.empty());
}

TEST_CASE("world: another player's moves place our copy, a little behind, then at its rest place") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.0f));
    w.Receive(MoveOf(0x50, 2100 * kMs, 2.0f));
    CHECK(Walk(w, 2100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}).send.empty());
    CHECK(w.MoverOf(0x50) == 1);
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2150 * kMs, poses);  // shows 2050: half way
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].address == 0x100);
    CHECK(poses[0].position[0] == doctest::Approx(1.5f));
    // Row 392: with its speed between the two moves (1 m in 100 ms), so it is followed each game frame.
    REQUIRE(poses[0].velocity);
    CHECK((*poses[0].velocity)[0] == doctest::Approx(10.0f));
    CHECK((*poses[0].velocity)[1] == doctest::Approx(0.0f));
    REQUIRE(poses[0].rotation);
    CHECK((*poses[0].rotation)[0] == doctest::Approx(1.0f));
    // Our copy goes where it is put; that is not us moving it.
    CHECK(Walk(w, 2200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.5f, 2.0f, 3.0f})}).send.empty());
    w.Receive(PlaceOf(0x50, 2.5f));
    CHECK(Walk(w, 2300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.0f, 2.0f, 3.0f})}).send.empty());
    poses.clear();
    w.Poses(2400 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(2.5f));
    REQUIRE(poses[0].velocity);  // row 392: held at its rest place: still (the Follower settles it there)
    CHECK((*poses[0].velocity)[0] == doctest::Approx(0.0f));
    // Held for half a second, then let be; settling after that is not a move of ours.
    CHECK(Walk(w, 2900 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f})}).send.empty());
    poses.clear();
    w.Poses(2950 * kMs, poses);
    CHECK(poses.empty());
    CHECK(w.MoverOf(0x50) == 0);
    CHECK(Walk(w, 3000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 1.8f, 3.0f})}).send.empty());
    CHECK(Walk(w, 4300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 1.8f, 3.0f})}).send.empty());
    // Later we push it ourselves.
    const auto out = Walk(w, 6000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 1.8f, 3.0f})}, proto::Vec3{3.0f, 1.8f, 4.0f});
    CHECK(Sent<proto::WorldMove>(out).size() == 1);
}

TEST_CASE("world: a push step starts from where our copy rests, not 5 cm on (fix-box-sync-0144)") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});  // rests at x 1.0
    // The pusher's game claims it once it is kBlockStartM out: its first move is already 1.05.
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.05f));
    w.Receive(MoveOf(0x50, 2050 * kMs, 1.25f));
    Walk(w, 2050 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2040 * kMs, poses);  // shows 1940: before the first move: still where it rests (was 1.05: a jump)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.0f));
    poses.clear();
    w.Poses(2075 * kMs, poses);  // shows 1975: half way from its rest (1950) to the first move
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.025f));
    poses.clear();
    w.Poses(2125 * kMs, poses);  // shows 2025: between the two moves, as before
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.15f));
    // A block is pushed, never lifted: its pusher's real Player here is not named its holder (its Lifter tried).
    CHECK(poses[0].held_by == 0);
    // It rests (its place), the mover goes quiet past kRemoteHoldUs and the next push step comes: it starts from the
    // place, not from that step's first move.
    w.Receive(PlaceOf(0x50, 1.25f));
    Walk(w, 2500 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.25f, 2.0f, 3.0f})});
    Walk(w, 3200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.25f, 2.0f, 3.0f})});
    w.Receive(MoveOf(0x50, 4000 * kMs, 1.3f));
    w.Receive(MoveOf(0x50, 4050 * kMs, 1.5f));
    Walk(w, 4050 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.25f, 2.0f, 3.0f})});
    poses.clear();
    w.Poses(4075 * kMs, poses);  // shows 3975: half way from 1.25 (3950) to 1.3 (4000)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.275f));
}

TEST_CASE("world: a new run of moves far from our copy is not drawn from it (fix-box-sync-0144)") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 9.0f));  // our copy is 8 m off: no slide across the room
    w.Receive(MoveOf(0x50, 2050 * kMs, 9.2f));
    Walk(w, 2050 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2040 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(9.0f));
}

TEST_CASE("world: a carried rock still names its carrier as its holder (row 414, fix-box-sync-0144)") {
    const char* const rock = "Obj_LiftRock_A_03";
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x900, 0x12, 1, rock)});
    w.Receive(MoveOf(0x12, 2000 * kMs, 1.2f, 3));
    w.Receive(MoveOf(0x12, 2050 * kMs, 1.4f, 3));
    Walk(w, 2050 * kMs, {Thing(0x900, 0x12, 1, rock)});
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2150 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].held_by == 3);
}

TEST_CASE("world: two players moving one object: the lower number keeps it") {
    // We are player 2 and pushing; player 1's moves come in: ours stop, theirs are placed.
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    CHECK(Sent<proto::WorldMove>(Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})})).size() == 1);
    w.Receive(MoveOf(0x50, 1150 * kMs, 0.8f, 1));
    CHECK(Walk(w, 1200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}).send.empty());
    CHECK(w.MoverOf(0x50) == 1);
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(1300 * kMs, poses);
    CHECK(poses.size() == 1);
    // We are player 2 and pushing; player 3's moves come in: ours go on, theirs are not placed.
    WorldSync v;
    Walk(v, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    Walk(v, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})});
    v.Receive(MoveOf(0x50, 1150 * kMs, 0.8f, 3));
    CHECK(Sent<proto::WorldMove>(Walk(v, 1200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})})).size() == 1);
    CHECK(v.MoverOf(0x50) == 2);
    poses.clear();
    v.Poses(1300 * kMs, poses);
    CHECK(poses.empty());
    // Between two other players the lower number's moves are the ones placed.
    WorldSync u;
    Walk(u, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, kLink, 4);
    u.Receive(MoveOf(0x50, 1100 * kMs, 5.0f, 3));
    u.Receive(MoveOf(0x50, 1110 * kMs, 9.0f, 1));
    u.Receive(MoveOf(0x50, 1120 * kMs, 5.1f, 3));
    Walk(u, 1200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, kLink, 4);
    CHECK(u.MoverOf(0x50) == 1);
    poses.clear();
    u.Poses(1400 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(9.0f));
}

TEST_CASE("world: a rolling boulder rolls for everyone as the nearest game rolls it (issue 84)") {
    const char* rock = "Obj_Kokiri_RollingRock_A_01";
    auto at = [rock](std::uint64_t t) {
        // It rolls 2 m a second along x past our Link, never resting.
        return Thing(0x100, 0x60, std::nullopt, rock, {1.0f + static_cast<float>(t - 1000) / 500.0f, 2.0f, 3.0f});
    };
    WorldSync a;  // player 1, beside it
    Walk(a, 1000 * kMs, {at(1000)}, kLink, 1);
    std::size_t moves = 0;
    for (std::uint64_t t = 1100; t <= 3000; t += 100) {
        const auto out = Walk(a, t * kMs, {at(t)}, kLink, 1);
        for (const auto& m : Sent<proto::WorldMove>(out)) {
            CHECK(m.flags == 0);  // rolling past Link is not carrying it
            ++moves;
        }
        CHECK(Sent<proto::WorldPlace>(out).empty());  // it never rests
    }
    CHECK(moves >= 15);
    CHECK(a.MoverOf(0x60) == 1);
    // Player 2 rolls its own copy too, beside it, but player 1's rolls come in: it follows them.
    WorldSync b;
    Walk(b, 1000 * kMs, {at(1000)}, kLink, 2);
    b.Receive(MoveOf(0x60, 1050 * kMs, 1.1f, 1));
    CHECK(Sent<proto::WorldMove>(Walk(b, 1100 * kMs, {at(1100)}, kLink, 2)).empty());
    for (std::uint64_t t = 1200; t <= 2000; t += 100) {
        b.Receive(MoveOf(0x60, (t - 50) * kMs, 1.0f + static_cast<float>(t - 1050) / 500.0f, 1));
        CHECK(Walk(b, t * kMs, {at(t + 300)}, kLink, 2).send.empty());  // its own roll drifted ahead
    }
    CHECK(b.MoverOf(0x60) == 1);
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(2000 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] < 1.0f + 1000.0f / 500.0f);  // player 1's place, not its own
    // Player 1 leaves: its rolls stop; after the quiet time player 2 rolls it for the others.
    bool took = false;
    for (std::uint64_t t = 2100; t <= 5000 && !took; t += 100) {
        took = !Sent<proto::WorldMove>(Walk(b, t * kMs, {at(t)}, kLink, 2)).empty();
    }
    CHECK(took);
}

TEST_CASE("world: a block first seen after it was moved goes to its rest place") {
    WorldSync w;
    Walk(w, 1000 * kMs, {});
    w.Receive(PlaceOf(0x50, 7.0f));  // the server's replay as we entered
    Walk(w, 1100 * kMs, {});
    Walk(w, 30000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(30050 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(7.0f));
    CHECK(Walk(w, 30200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {7.0f, 2.0f, 3.0f})}).send.empty());
    Walk(w, 30600 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {7.0f, 2.0f, 3.0f})});
    poses.clear();
    w.Poses(30650 * kMs, poses);
    CHECK(poses.empty());
}

TEST_CASE("world: a carried pot is moved for the others and breaks where it lands") {
    WorldSync a;  // the carrier
    Walk(a, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    auto out = Walk(a, 1100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01", {1.0f, 3.2f, 3.6f})});
    REQUIRE(Sent<proto::WorldMove>(out).size() == 1);
    out = Walk(a, 1200 * kMs, {Thing(0x100, 0x11, 0, "Obj_Pot_A_01", {1.0f, 2.0f, 8.0f})});
    CHECK(Sent<proto::WorldBreak>(out).size() == 1);
    CHECK(Sent<proto::WorldMove>(out).empty());  // broken: no more moves
    CHECK(a.MoverOf(0x11) == 0);
    WorldSync b;  // the watcher
    Walk(b, 1000 * kMs, {Thing(0x900, 0x11, 1, "Obj_Pot_A_01")});
    Walk(b, 5000 * kMs, {Thing(0x900, 0x11, 1, "Obj_Pot_A_01")});
    b.Receive(MoveOf(0x11, 5000 * kMs, 1.0f));
    Walk(b, 5100 * kMs, {Thing(0x900, 0x11, 1, "Obj_Pot_A_01")});
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(5150 * kMs, poses);
    CHECK(poses.size() == 1);
    b.Receive(BreakOf(0x11));
    CHECK(Walk(b, 5200 * kMs, {Thing(0x900, 0x11, 1, "Obj_Pot_A_01")}).lives.size() == 1);
    poses.clear();
    b.Poses(5250 * kMs, poses);
    CHECK(poses.empty());  // it is breaking: not placed any more
}

TEST_CASE("world: a rock lifted, held still, then carried on follows the carrier, not its old rest place (row 305)") {
    // Seen in game (carry-304-182cd53b-3): the carrier held the rock still after the lift (its rest place came), then
    // walked on with it; the other game's copy stayed at the lift spot.
    const char* const rock = "Obj_LiftRock_A_03";
    const auto at = [](float x) { return proto::Vec3{x, 2.0f, 3.0f}; };
    WorldSync b;  // the watcher
    Walk(b, 1000 * kMs, {Thing(0x900, 0x12, 1, rock)});
    b.Receive(MoveOf(0x12, 2000 * kMs, 1.0f));
    b.Receive(MoveOf(0x12, 2050 * kMs, 1.2f));
    Walk(b, 2050 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.0f))});
    b.Receive(PlaceOf(0x12, 1.2f));  // held still kRestUs: the carrier's place
    Walk(b, 2500 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    // A late move from before the place (unreliable vs reliable channel) leaves the place alone.
    b.Receive(MoveOf(0x12, 2090 * kMs, 1.1f));
    Walk(b, 2550 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(2600 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.2f));
    // It walks on with it: moves sent after the place.
    b.Receive(MoveOf(0x12, 2600 * kMs, 2.0f));
    b.Receive(MoveOf(0x12, 2650 * kMs, 3.0f));
    Walk(b, 2650 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    poses.clear();
    b.Poses(2725 * kMs, poses);  // shows 2625: between the two moves
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(2.5f));
    // A gap in the moves longer than the show delay: the copy holds the carrier's newest pose (the old place pulled
    // it back to the lift spot here).
    poses.clear();
    b.Poses(2900 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(3.0f));
    // A gap past kRemoteHoldUs ends the following where the copy is; it is not put back at the old place.
    Walk(b, 3400 * kMs, {Thing(0x900, 0x12, 1, rock, at(3.0f))});
    poses.clear();
    b.Poses(3450 * kMs, poses);
    CHECK(poses.empty());
    // Its new rest place comes: the copy goes there.
    b.Receive(PlaceOf(0x12, 3.5f));
    Walk(b, 3500 * kMs, {Thing(0x900, 0x12, 1, rock, at(3.0f))});
    poses.clear();
    b.Poses(3550 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(3.5f));
}

TEST_CASE("world: a rock taken again over a slow link (500 ms one way) still follows the carrier (row 305 part 2)") {
    // In the carrier's clock: lift moves to 2050, held still, its place sent at 2450 (kRestUs after its last move),
    // taken again at 2500. Each reaches us 500 ms later; the arrival test alone (kPlaceStaleUs, 300 ms) kept the place.
    const char* const rock = "Obj_LiftRock_A_03";
    const auto at = [](float x) { return proto::Vec3{x, 2.0f, 3.0f}; };
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x900, 0x12, 1, rock)});
    b.Receive(MoveOf(0x12, 2000 * kMs, 1.0f));
    b.Receive(MoveOf(0x12, 2050 * kMs, 1.2f));
    Walk(b, 2550 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.0f))});
    b.Receive(PlaceOf(0x12, 1.2f));
    Walk(b, 2950 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    // A late move from before the place, slower still: it leaves the place alone in both clocks.
    b.Receive(MoveOf(0x12, 2060 * kMs, 1.1f));
    Walk(b, 2960 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(2970 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.2f));
    // Taken again: 2500 + 300 < 2950 (the arrival test keeps the place), 2500 > 2050 + 350 (the carrier's clock drops it).
    b.Receive(MoveOf(0x12, 2500 * kMs, 2.0f));
    Walk(b, 3000 * kMs, {Thing(0x900, 0x12, 1, rock, at(1.2f))});
    b.Receive(MoveOf(0x12, 2550 * kMs, 3.0f));
    Walk(b, 3050 * kMs, {Thing(0x900, 0x12, 1, rock, at(2.0f))});
    poses.clear();
    b.Poses(3200 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(3.0f));  // not the old place 1.2
}

TEST_CASE("world: a place with no move of its placer before it (the server's replay) keeps the arrival test") {
    const char* const rock = "Obj_LiftRock_A_03";
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x900, 0x12, 1, rock)});
    b.Receive(PlaceOf(0x12, 1.2f));  // the replay as we entered: we had no move from its placer
    Walk(b, 2000 * kMs, {Thing(0x900, 0x12, 1, rock)});
    b.Receive(MoveOf(0x12, 1500 * kMs, 1.1f));  // sent > kPlaceStaleUs before the place came: older than it
    Walk(b, 2010 * kMs, {Thing(0x900, 0x12, 1, rock, {1.2f, 2.0f, 3.0f})});
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(2020 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.2f));
    b.Receive(MoveOf(0x12, 1800 * kMs, 2.0f));  // within kPlaceStaleUs of the place: newer, it wins
    Walk(b, 2050 * kMs, {Thing(0x900, 0x12, 1, rock, {1.2f, 2.0f, 3.0f})});
    poses.clear();
    b.Poses(2300 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(2.0f));
}

TEST_CASE("world: Reset and a reused address start clean") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    w.Receive(BreakOf(0x11));
    w.Reset();
    CHECK(w.Count() == 0);
    Walk(w, 2000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
    CHECK_FALSE(w.Broken(0x11));
    // The same address with another placement is another object: no break from the life change.
    CHECK(Walk(w, 2100 * kMs, {Thing(0x100, 0x77, 0, "Obj_Pot_A_01")}).send.empty());
    CHECK(w.Count() == 1);
}

TEST_CASE("world: our sword passing a sign sends a hit, another player's hit is given to our sign") {
    const char* sign = "Obj_GuidePost_A_02";
    CHECK(CoopWorld::IsSign(sign));
    CHECK(CoopWorld::IsSign("Obj_Kokiri_Signboard_A_01"));
    CHECK_FALSE(CoopWorld::IsSign("Obj_Pot_A_01"));
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x70, 100, sign), Thing(0x200, 0x71, 100, sign, {30.0f, 2.0f, 3.0f})});
    const float nan = std::numeric_limits<float>::quiet_NaN();
    proto::GrassCut swing;
    swing.scene = kScene;
    swing.position = {1.0f, 3.0f, 4.5f};  // 1.5 m off: just in reach
    swing.radius = 0.5f;
    swing.sweep = {proto::Vec3{1.2f, 3.1f, 3.4f}, proto::Vec3{0.4f, 3.0f, 3.9f}, proto::Vec3{nan, nan, nan}};
    WorldSync::Out out;
    w.Swing(swing, kLink, 1100 * kMs, out);
    REQUIRE(Sent<proto::WorldHit>(out).size() == 1);
    const proto::WorldHit hit = Sent<proto::WorldHit>(out)[0];
    CHECK(hit.hash == 0x70);
    CHECK(hit.at == proto::Vec3{1.2f, 3.1f, 3.4f});  // the nearest point of the swing
    CHECK(hit.from == kLink);
    CHECK(proto::encode(proto::Message{hit}).has_value());
    // The next slots of the same swing do not send it again; a later swing does.
    out = {};
    w.Swing(swing, kLink, 1150 * kMs, out);
    CHECK(out.send.empty());
    w.Swing(swing, kLink, 1500 * kMs, out);
    CHECK(Sent<proto::WorldHit>(out).size() == 1);
    // A cut that is no sword swing (an AI's sphere), or one for another scene, is nothing.
    out = {};
    proto::GrassCut sphere = swing;
    sphere.sweep = {proto::Vec3{nan, nan, nan}, proto::Vec3{nan, nan, nan}, proto::Vec3{nan, nan, nan}};
    w.Swing(sphere, kLink, 3000 * kMs, out);
    swing.scene = "Market";
    w.Swing(swing, kLink, 3000 * kMs, out);
    CHECK(out.send.empty());

    // The other game: the hit waits for the sign, then goes to it once.
    WorldSync b;
    Walk(b, 1000 * kMs, {});
    proto::WorldHit got = hit;
    got.player_number = 1;
    b.Receive(got);
    CHECK(Walk(b, 1100 * kMs, {}).hits.empty());
    CHECK(Walk(b, 2000 * kMs, {Thing(0x900, 0x70, 100, sign)}).hits.empty());  // just loaded
    const auto given = Walk(b, 2400 * kMs, {Thing(0x900, 0x70, 100, sign)});
    REQUIRE(given.hits.size() == 1);
    CHECK(given.hits[0].address == 0x900);
    CHECK(given.hits[0].at == hit.at);
    CHECK(given.hits[0].from == kLink);
    CHECK(given.send.empty());
    CHECK(Walk(b, 2500 * kMs, {Thing(0x900, 0x70, 100, sign)}).hits.empty());
}
namespace {

// A sign in fake memory for the probe: the actor, its component table at
// +0x270 and two components (table +0x10 and +0x2b8).
struct FakeSign {
    static constexpr std::uint64_t kActor = 0x10000000;
    static constexpr std::uint64_t kTable = 0x20000000;
    static constexpr std::uint64_t kLife = 0x30000000;
    static constexpr std::uint64_t kCut = 0x40000000;
    static constexpr std::uint64_t kPoint = 0x50000000;  // table +0x268: the cut point and flag
    std::map<std::uint64_t, std::uint64_t> words;
    int reads = 0;

    FakeSign() {
        words[kActor + 0x270] = kTable;
        words[kTable + 0x10] = kCut;
        words[kTable + 0x2b8] = kLife;
        words[kTable + 0x2c0] = kLife;  // the same component twice: read once
        words[kTable + 0x268] = kPoint;
    }
    std::optional<std::uint64_t> operator()(std::uint64_t a) {
        ++reads;
        const auto in = [a](std::uint64_t base, std::uint64_t size) { return a >= base && a < base + size; };
        if (!in(kActor, 0x600) && !in(kTable, 0x300) && !in(kLife, 0x200) && !in(kCut, 0x200) &&
            !in(kPoint, 0x200)) {
            return std::nullopt;
        }
        const auto it = words.find(a);
        return it == words.end() ? 0 : it->second;
    }
};

} // namespace

TEST_CASE("sign probe: names where a word is") {
    using CoopWorld::SignProbe;
    CHECK(SignProbe::Where(0x4a8) == "actor+0x4a8");
    CHECK(SignProbe::Where((1ull << 32) | 0x2b8) == "table+0x2b8");
    CHECK(SignProbe::Where(((2ull + 0x57) << 32) | 0x40) == "c+0x2b8+0x40");
    CHECK(SignProbe::Where(0) == "actor+0x0");
    CHECK(SignProbe::Where(2ull << 32) == "c+0x0+0x0");
}

TEST_CASE("sign probe: logs what a cut changed, without the counters") {
    using CoopWorld::SignProbe;
    FakeSign mem;
    SignProbe p;
    auto read = [&mem](std::uint64_t a) { return mem(a); };
    const SignProbe::Sign sign{FakeSign::kActor, 0x70, "Obj_GuidePost_A_02", {1.0f, 2.0f, 3.0f}};
    const std::optional<proto::Vec3> link = proto::Vec3{2.0f, 2.0f, 3.0f};
    CHECK(p.Look(read, {sign}, link, 1000 * kMs).empty());  // first copy
    mem.words[FakeSign::kLife + 0x8] = 1;                    // a counter
    CHECK(p.Look(read, {sign}, link, 1500 * kMs).empty());  // too soon for a copy
    CHECK(p.Look(read, {sign}, link, 2000 * kMs).empty());  // second copy: the counter is noisy
    // The cut: a word of a component, a bit of the actor, a new table entry.
    mem.words[FakeSign::kLife + 0x8] = 2;
    mem.words[FakeSign::kCut + 0x40] = 1;
    mem.words[FakeSign::kActor + 0x4a8] = 0x800000;
    p.Hit(sign, true, 2600 * kMs);  // the swing is read later than the cut
    p.Hit(sign, false, 2700 * kMs);  // a second hit does not start again
    CHECK(p.Look(read, {sign}, link, 2800 * kMs).empty());
    auto lines = p.Look(read, {sign}, link, 3100 * kMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("sign probe: 0000000000000070 Obj_GuidePost_A_02 our cut +0.5 s: 2 words changed:") == 0);
    CHECK(lines[0].find("c+0x10+0x40:0>1") != std::string::npos);
    CHECK(lines[0].find("actor+0x4a8:0>800000") != std::string::npos);
    CHECK(lines[0].find("c+0x2b8+0x8") == std::string::npos);  // the counter
    CHECK(p.Look(read, {sign}, link, 4000 * kMs).empty());
    lines = p.Look(read, {sign}, link, 4600 * kMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("our cut +2.0 s: 2 words changed") != std::string::npos);
    // Done: copies start again, with nothing to report.
    CHECK(p.Look(read, {sign}, link, 5000 * kMs).empty());
    CHECK(p.Look(read, {sign}, link, 7000 * kMs).empty());
}

TEST_CASE("sign probe: a given hit, a hit with no copy before it, a far sign") {
    using CoopWorld::SignProbe;
    FakeSign mem;
    SignProbe p;
    auto read = [&mem](std::uint64_t a) { return mem(a); };
    const SignProbe::Sign sign{FakeSign::kActor, 0x70, "Obj_GuidePost_A_02", {1.0f, 2.0f, 3.0f}};
    // Far from our Link: not read.
    CHECK(p.Look(read, {sign}, proto::Vec3{40.0f, 2.0f, 3.0f}, 1000 * kMs).empty());
    CHECK(mem.reads == 0);
    // Hit with no copy from before it.
    p.Hit(sign, false, 1100 * kMs);
    auto lines = p.Look(read, {sign}, proto::Vec3{40.0f, 2.0f, 3.0f}, 1700 * kMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("given hit +0.6 s: no copy from before the hit") != std::string::npos);
    // A given hit lands after the call: a copy taken just now is from before it.
    SignProbe q;
    const std::optional<proto::Vec3> near = proto::Vec3{6.0f, 2.0f, 3.0f};
    CHECK(q.Look(read, {sign}, near, 1000 * kMs).empty());
    q.Hit(sign, false, 1000 * kMs);
    mem.words[FakeSign::kCut + 0x48] = 5;
    lines = q.Look(read, {sign}, near, 1500 * kMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("given hit +0.5 s: 1 words changed: c+0x10+0x48:0>5") != std::string::npos);
    // A sign that left the walk is forgotten; with a hit still to report, that is logged.
    lines = q.Look(read, {}, near, 1600 * kMs);  // its +2 s line was still to come
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("given hit: gone after the hit (+0.6 s)") != std::string::npos);
    CHECK(q.Look(read, {sign}, near, 1700 * kMs).empty());
    q.Hit(sign, true, 2000 * kMs);
    lines = q.Look(read, {}, near, 2300 * kMs);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "sign probe: 0000000000000070 Obj_GuidePost_A_02 our cut: gone after the hit (+0.3 s)");
    CHECK(q.Look(read, {}, near, 2400 * kMs).empty());
    CHECK(q.Look(read, {sign}, near, 3600 * kMs).empty());
}

TEST_CASE("sign cut: our cut's words go out as SIGN_CUT and are written into the other game's sign") {
    using CoopWorld::SignProbe;
    const char* name = "Obj_GuidePost_A_02";
    FakeSign mem;
    auto read = [&mem](std::uint64_t a) { return mem(a); };
    WorldSync w;
    WorldSync::Out out;
    Walk(w, 1000 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)});
    w.ProbeSigns(read, 1000 * kMs, out);
    CHECK(out.send.empty());
    // The cut: the point (into an empty word) and the flag, words off the list, the hit record.
    mem.words[FakeSign::kPoint + 0x98] = 0x42ccd1dec0f55bf7;
    mem.words[FakeSign::kPoint + 0x1e8] = 0x800c000080f3;
    mem.words[FakeSign::kPoint + 0x1f0] = 5;                  // not on the list
    mem.words[FakeSign::kCut + 0x18] = 0x800c000080f3;         // entry 0x10: not on the list
    mem.words[FakeSign::kLife + 0x1f8] = 0x4004000000060001;  // the hit record
    const float nan = std::numeric_limits<float>::quiet_NaN();
    proto::GrassCut swing;
    swing.scene = kScene;
    swing.position = {1.2f, 3.0f, 3.4f};
    swing.radius = 0.5f;
    swing.sweep = {proto::Vec3{1.2f, 3.1f, 3.4f}, proto::Vec3{nan, nan, nan}, proto::Vec3{nan, nan, nan}};
    w.Swing(swing, kLink, 1400 * kMs, out);
    REQUIRE(Sent<proto::WorldHit>(out).size() == 1);
    proto::WorldHit hit = Sent<proto::WorldHit>(out)[0];
    out = {};
    Walk(w, 1900 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)});
    w.ProbeSigns(read, 1900 * kMs, out);
    REQUIRE(Sent<proto::SignCut>(out).size() == 1);
    proto::SignCut cut = Sent<proto::SignCut>(out)[0];
    CHECK(cut.scene == kScene);
    CHECK(cut.hash == 0x70);
    const std::uint64_t entry = 2 + 0x268 / 8;
    REQUIRE(cut.words.size() == 2);
    CHECK(cut.words[0] == proto::SignWord{(entry << 32) | 0x98, 0x42ccd1dec0f55bf7});
    CHECK(cut.words[1] == proto::SignWord{(entry << 32) | 0x1e8, 0x800c000080f3});
    CHECK(proto::encode(proto::Message{cut}).has_value());
    // Only once: the +2 s lines send nothing.
    out = {};
    w.ProbeSigns(read, 3500 * kMs, out);
    CHECK(out.send.empty());

    // The other game: the hit first, then the words once its probe has a copy.
    FakeSign other;
    auto read_b = [&other](std::uint64_t a) { return other(a); };
    WorldSync b;
    WorldSync::Out probe;
    Walk(b, 1000 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)});
    b.ProbeSigns(read_b, 1000 * kMs, probe);  // B stood near the sign: the probe has its copy
    hit.player_number = 1;
    cut.player_number = 1;
    // A word off the list, as a buggy or hostile sender might send it: dropped.
    cut.words.push_back({(4ull << 32) | 0x18, 1});
    b.Receive(hit);
    b.Receive(cut);
    auto step = Walk(b, 1500 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)});
    CHECK(step.hits.size() == 1);
    CHECK(step.words.empty());
    CHECK(Walk(b, 1600 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)}).words.empty());  // 0.2 s after the hit
    step = Walk(b, 1700 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)});
    REQUIRE(step.words.size() == 2);
    CHECK(step.words[0].part.table == FakeSign::kTable);
    CHECK(step.words[0].part.component == FakeSign::kPoint);
    CHECK(std::any_of(step.notes.begin(), step.notes.end(), [](const std::string& n) {
        return n.find("cut by another player: 2 of 3 words to write") != std::string::npos;
    }));
    // The write goes where the probe saw the component, after the checks.
    CHECK(b.SignWordTarget(read_b, step.words[0]) == FakeSign::kPoint + 0x98);
    CHECK(b.SignWordTarget(read_b, step.words[1]) == FakeSign::kPoint + 0x1e8);
    auto moved = step.words[0];
    other.words[FakeSign::kTable + 0x268] = FakeSign::kCut;  // the table changed since the copy
    std::string why;
    CHECK_FALSE(b.SignWordTarget(read_b, moved, &why).has_value());
    CHECK(why.find("component moved") != std::string::npos);
    other.words[FakeSign::kTable + 0x268] = FakeSign::kPoint;
    moved.part.component = 0x7;  // not a pointer
    CHECK_FALSE(b.SignWordTarget(read_b, moved).has_value());
    moved = step.words[0];
    moved.hash = 0x71;  // the actor is another sign now
    CHECK_FALSE(b.SignWordTarget(read_b, moved).has_value());
    moved = step.words[0];
    moved.key = (moved.key & ~0xffffffffull) | 0x1f0;  // off the list
    CHECK_FALSE(b.SignWordTarget(read_b, moved).has_value());
    other.words[FakeSign::kPoint + 0x98] = 0x42cd0ee8c0eedabe;  // a transform there now
    why.clear();
    CHECK_FALSE(b.SignWordTarget(read_b, step.words[0], &why).has_value());
    CHECK(why.find("holds 42cd0ee8c0eedabe here") != std::string::npos);
    moved = step.words[0];
    moved.key = (moved.key & ~0xffffffffull) | 0x1f0;
    why.clear();
    CHECK_FALSE(b.SignWordTarget(read_b, moved, &why).has_value());
    CHECK(why == "word off the list");
    CHECK(Walk(b, 1900 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)}).words.empty());  // once

    // A game entering later gets the words (no hit) once the sign is loaded and copied.
    FakeSign third;
    WorldSync c;
    Walk(c, 1000 * kMs, {});
    c.Receive(cut);
    CHECK(Walk(c, 1100 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)}).words.empty());  // just loaded
    c.ProbeSigns([&third](std::uint64_t a) { return third(a); }, 1100 * kMs, probe);
    CHECK(Walk(c, 1400 * kMs, {Thing(FakeSign::kActor, 0x70, 100, name)}).words.size() == 2);
}

TEST_CASE("sign cut: the message checks its words") {
    proto::SignCut m;
    m.player_number = 1;
    m.scene = kScene;
    m.hash = 0x70;
    CHECK_FALSE(proto::encode(proto::Message{m}).has_value());  // no words
    m.words = {{(4ull << 32) | 0x18, 1}};
    const auto bytes = proto::encode(proto::Message{m});
    REQUIRE(bytes.has_value());
    proto::Message back;
    REQUIRE(proto::decode(*bytes, back) == proto::Error::none);
    CHECK(std::get<proto::SignCut>(back) == m);
    CHECK(static_cast<int>(proto::type_of(back)) == 80);
    for (const std::uint64_t key : std::vector<std::uint64_t>{0x18, (1ull << 32) | 0x18, (4ull << 32) | 0x1c,
                                    (4ull << 32) | 0x200, (0x62ull << 32)}) {
        m.words = {{key, 1}};
        CHECK_FALSE(proto::encode(proto::Message{m}).has_value());
    }
    m.words.assign(proto::kMaxSignCutWords + 1, {(4ull << 32) | 0x18, 1});
    CHECK_FALSE(proto::encode(proto::Message{m}).has_value());
}

TEST_CASE("sign cut: what another player's word may be written over") {
    using CoopWorld::SignWordWritable;
    CHECK(SignWordWritable(0x8004000080f3, 0x800c000080f3));      // a flag
    CHECK(SignWordWritable(0x7fc00000, 0x3e13b645));              // NaN to a float
    CHECK(SignWordWritable(0, 0x42ccd1dec0f55bf7));               // a point into an empty word
    CHECK_FALSE(SignWordWritable(0x42cd0ee8c0eedabe, 0x42cd0edac0ee8696));  // over a transform
    CHECK_FALSE(SignWordWritable(0x42cd0ee8c0eedabe, 0));
    CHECK_FALSE(SignWordWritable(0, 0x214ba36b18));               // a heap pointer
    CHECK_FALSE(SignWordWritable(0x214ba36b18, 1));               // over one
    CHECK(CoopWorld::SignCutKeyAllowed(((2ull + 0x268 / 8) << 32) | 0x1e8));
    CHECK(CoopWorld::SignCutKeyAllowed(((2ull + 0x130 / 8) << 32) | 0xb0));
    CHECK_FALSE(CoopWorld::SignCutKeyAllowed(((2ull + 0x268 / 8) << 32) | 0x1f0));
    CHECK_FALSE(CoopWorld::SignCutKeyAllowed(((2ull + 0x2b8 / 8) << 32) | 0x1f8));
    CHECK_FALSE(CoopWorld::SignCutKeyAllowed(0x268));
    // The world sync drops a pointer and another scene's cut.
    FakeSign mem;
    WorldSync b;
    WorldSync::Out probe;
    Walk(b, 1000 * kMs, {Thing(FakeSign::kActor, 0x70, 100, "Obj_GuidePost_A_02")});
    b.ProbeSigns([&mem](std::uint64_t a) { return mem(a); }, 1000 * kMs, probe);
    const std::uint64_t entry = 2 + 0x268 / 8;
    proto::SignCut cut;
    cut.player_number = 1;
    cut.scene = kScene;
    cut.hash = 0x70;
    cut.words = {{(entry << 32) | 0x98, 0x214ba36b18}, {(entry << 32) | 0x1e8, 1}};
    b.Receive(cut);
    const auto step = Walk(b, 1500 * kMs, {Thing(FakeSign::kActor, 0x70, 100, "Obj_GuidePost_A_02")});
    REQUIRE(step.words.size() == 1);
    CHECK(step.words[0].value == 1);
    cut.scene = "Market";
    b.Receive(cut);
    CHECK(Walk(b, 2000 * kMs, {Thing(FakeSign::kActor, 0x70, 100, "Obj_GuidePost_A_02")}).words.empty());
}

TEST_CASE("gimmick probe: names of switches, water planes, shutters, torches and lifts") {
    for (const char* n : {"Obj_StepSwitch_A_01", "Obj_InsideJabu_Jabu_StepSwitch_A_01", "Obj_EyeSwitch_A_02",
                          "Obj_SwitchHit_A_01", "Obj_WaterTemple_WaterPlane_A_03", "Obj_Well_WaterPlane_A_01",
                          "Obj_WaterTemple_SwitchShutter_A_01", "Obj_ForestTemple_SwitchCandleStick_A_01",
                          "Obj_CandleStick_A_01", "Obj_InsideTheDekuTree_ElevatorLift_A_01",
                          "Obj_FireTemple_MoveFloor_A_01", "Obj_SolarSwitch_A_01", "Obj_MovableBox_A_01",
                          "Obj_MovableBox_BasePosAnchor", "Obj_InsideTheDekuTree_FallingLadder_A_01",
                          "Obj_InsideTheDekuTree_Stopper_A_01", "Obj_InsideTheDekuTree_FallingFloor_A_02"}) {
        CAPTURE(n);
        CHECK(CoopWorld::IsGimmick(n));
    }
    CHECK(CoopWorld::IsGimmick("Enemy_Scrub_Deku_Brothers"));    // dungeon-switches: the 2-3-1 probe
    CHECK(CoopWorld::IsGimmick("Scrub_Deku_Brothers_Manager"));
    CHECK_FALSE(CoopWorld::IsGimmick("Enemy_Scrub_Deku"));
    for (const char* n : {"Obj_Pot_A_01", "Enemy_Stalchild", "Land_Kokiri_WaterPlane_A_01", "Obj_TBox_A_01"}) {
        CAPTURE(n);
        CHECK_FALSE(CoopWorld::IsGimmick(n));
    }
}

TEST_CASE("gimmick probe: a word that steps once is logged, one that keeps moving is muted") {
    std::map<std::uint64_t, std::uint64_t> mem;
    constexpr std::uint64_t kAt = 0x10000;
    for (std::uint64_t i = 0; i < 0x600; i += 8) mem[kAt + i] = 0;  // the actor, no component table
    const CoopWorld::SignProbe::ReadWord read = [&](std::uint64_t a) -> std::optional<std::uint64_t> {
        const auto it = mem.find(a);
        if (it == mem.end()) return std::nullopt;
        return it->second;
    };
    CoopWorld::GimmickProbe probe;
    std::vector<CoopWorld::GimmickProbe::Gimmick> g(1);
    g[0].address = kAt;
    g[0].hash = 0x1234;
    g[0].name = "Obj_StepSwitch_A_01";
    g[0].position = {2.0f, 0.0f, 0.0f};
    const std::optional<coop::protocol::Vec3> link = coop::protocol::Vec3{0.0f, 0.0f, 0.0f};
    std::uint64_t t = 1'000'000;
    const auto look = [&] {
        t += CoopWorld::GimmickProbe::kEveryUs;
        return probe.Look(read, g, link, t);
    };
    auto lines = look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("watching") != std::string::npos);
    CHECK(look().empty());
    CHECK(look().empty());  // two equal copies now
    mem[kAt + 0x100] = 1;  // pressed
    lines = look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("Obj_StepSwitch_A_01") != std::string::npos);
    CHECK(lines[0].find("actor+0x100:0>1") != std::string::npos);
    CHECK(look().empty());  // stays pressed: no step
    CHECK(look().empty());
    mem[kAt + 0x100] = 0;  // released
    lines = look();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("actor+0x100:1>0") != std::string::npos);

    // A timer: steps every time it is stable for two copies... it never is,
    // so it is never logged; one that steps every third look is muted after 6.
    int logged = 0;
    for (int i = 0; i < 40; ++i) {
        if (i % 3 == 0) mem[kAt + 0x180] += 1;
        for (const auto& l : look()) logged += l.find("actor+0x180") != std::string::npos ? 1 : 0;
    }
    CHECK(logged == CoopWorld::GimmickProbe::kNoisySteps);

    // Out of reach: forgotten, and nothing read.
    g[0].position = {40.0f, 0.0f, 0.0f};
    mem[kAt + 0x100] = 7;
    CHECK(look().empty());
}

namespace {
const char* const kPillar = "Obj_FireTemple_HammerSlipPillar_A_01";
Seen Fallen(std::uint64_t address, std::uint64_t hash, std::optional<std::int32_t> life) {
    // Fallen over: a metre and a half lower and further on (a bridge now).
    return Thing(address, hash, life, kPillar, proto::Vec3{3.5f, 0.5f, 3.0f});
}
} // namespace

TEST_CASE("world: hammer pillars fall for everyone and are never moved or deleted (breakables)") {
    CHECK(CoopWorld::IsFaller(kPillar));
    CHECK(CoopWorld::IsFaller("Obj_FireTemple_HammerSlipPillar_A_02"));
    CHECK_FALSE(CoopWorld::IsFaller("Obj_Pot_A_01"));
    CHECK_FALSE(CoopWorld::IsBreakable(kPillar));  // the object sharing leaves it alone

    // Ours: the hammer takes its life, it falls; the break is sent once, the fall is no move.
    WorldSync a;
    Walk(a, 1000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    const auto hit = Walk(a, 1100 * kMs, {Thing(0x100, 0x11, 0, kPillar)});
    REQUIRE(Sent<proto::WorldBreak>(hit).size() == 1);
    for (std::uint64_t t = 1200; t < 4000; t += 100) {
        const auto out = Walk(a, t * kMs, {Fallen(0x100, 0x11, 0)});
        CHECK(Sent<proto::WorldMove>(out).empty());
        CHECK(Sent<proto::WorldPlace>(out).empty());
        CHECK(Sent<proto::WorldBreak>(out).empty());
    }
    CHECK(a.Removes().empty());

    // Another player's: life 0 is written, again each second while it stands, never deleted.
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    Walk(b, 5000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    b.Receive(BreakOf(0x11));
    auto out = Walk(b, 5100 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].address == 0x100);
    CHECK(out.lives[0].life == 0);
    CHECK(out.send.empty());
    CHECK(Walk(b, 5600 * kMs, {Thing(0x100, 0x11, 1, kPillar)}).lives.empty());
    CHECK(Walk(b, 6200 * kMs, {Thing(0x100, 0x11, 1, kPillar)}).lives.size() == 1);  // again
    for (std::uint64_t t = 6300; t < 20000; t += 100) {
        out = Walk(b, t * kMs, {Fallen(0x100, 0x11, 0)});  // it fell
        CHECK(out.lives.empty());
        CHECK(Sent<proto::WorldMove>(out).empty());
    }
    CHECK(b.Removes().empty());

    // A game that loads the room after the break: no delete; a pillar that loaded
    // standing is felled, one that loaded fallen (life 0) is left as it is.
    WorldSync c;
    c.Receive(BreakOf(0x11));
    c.Receive(BreakOf(0x22));
    out = Walk(c, 1000 * kMs, {Thing(0x100, 0x11, 1, kPillar), Fallen(0x200, 0x22, 0)});
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].address == 0x100);
    for (std::uint64_t t = 1100; t < 10000; t += 100) {
        Walk(c, t * kMs, {Fallen(0x100, 0x11, 0), Fallen(0x200, 0x22, 0)});
    }
    CHECK(c.Removes().empty());
}

// sync-holes-sweep-0152 p5: the falling icicles are fallers. A break (a hit, or the shatter that ends a fall over our
// Link) is sent once; the fall itself is never a move. Another game's break writes life 0 here, never a delete.
TEST_CASE("world: sync-holes p5: an icicle's break is shared, its fall never") {
    const char* const kIcicle = "Obj_FallingIcicle_A_01";
    for (const char* name : {kIcicle, "Obj_FallingIcicle_A_02"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsFaller(name));
        CHECK(CoopWorld::IsWorldObject(name));  // the walk hands it to WorldSync
        CHECK_FALSE(CoopWorld::IsBreakable(name));  // no copy, no owner samples, no DAMAGE
        CHECK_FALSE(CoopObjects::IsShared(name));
        CHECK_FALSE(CoopWorld::IsMovable(name));
        CHECK_FALSE(CoopWorld::IsShifter(name));
    }
    CHECK_FALSE(CoopWorld::IsFaller("Land_IceCave_Icicles_B_01"));  // scenery

    // Ours, hit while hanging: one break, no move.
    WorldSync a;
    Walk(a, 1000 * kMs, {Thing(0x100, 0x11, 4, kIcicle)});
    REQUIRE(Sent<proto::WorldBreak>(Walk(a, 1100 * kMs, {Thing(0x100, 0x11, 0, kIcicle)})).size() == 1);

    // Ours, it fell over our Link and shattered there (gone from the walk 0.5 m over him): the fall sends nothing,
    // its end is the break, once.
    WorldSync f;
    std::size_t breaks = 0;
    for (std::uint64_t t = 1000; t <= 1400; t += 100) {
        const float y = 6.0f - static_cast<float>(t - 1000) / 100.0f;  // 6 m -> 2 m
        const auto out = Walk(f, t * kMs, {Thing(0x200, 0x22, 4, kIcicle, proto::Vec3{1.0f, y, 4.0f})});
        CHECK(Sent<proto::WorldMove>(out).empty());
        CHECK(Sent<proto::WorldPlace>(out).empty());
        breaks += Sent<proto::WorldBreak>(out).size();
    }
    for (std::uint64_t t = 1500; t < 6000; t += 100) {
        const auto out = Walk(f, t * kMs, {});
        CHECK(Sent<proto::WorldMove>(out).empty());
        breaks += Sent<proto::WorldBreak>(out).size();
    }
    CHECK(breaks == 1);
    CHECK(f.Removes().empty());

    // Another player's: life 0 written (its own break plays), again each second while it hangs, never deleted.
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x100, 0x11, 4, kIcicle)});
    Walk(b, 5000 * kMs, {Thing(0x100, 0x11, 4, kIcicle)});
    b.Receive(BreakOf(0x11));
    auto out = Walk(b, 5100 * kMs, {Thing(0x100, 0x11, 4, kIcicle)});
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].address == 0x100);
    CHECK(out.lives[0].life == 0);
    CHECK(out.send.empty());
    CHECK(Walk(b, 6200 * kMs, {Thing(0x100, 0x11, 4, kIcicle)}).lives.size() == 1);  // again
    for (std::uint64_t t = 6300; t < 9000; t += 100) {
        out = Walk(b, t * kMs, {Thing(0x100, 0x11, 0, kIcicle)});  // broken
        CHECK(out.lives.empty());
        CHECK(Sent<proto::WorldMove>(out).empty());
    }
    CHECK(b.Removes().empty());
}

// census-families-rest-0152 p12: a palm fruit is a breakable (one break, one roll) that is never moved: it hangs from
// its palm's bone in every game, and its sway and fall are each game's own.
TEST_CASE("world: census p12: a palm fruit's break is shared once, its fall never") {
    const char* const kFruit = "Obj_Gerudo_PalmFruit_A_01";
    CHECK(CoopWorld::IsHungFruit(kFruit));
    CHECK_FALSE(CoopWorld::IsHungFruit("Obj_Gerudo_PalmTree_A_01"));
    CHECK(CoopWorld::IsWorldObject(kFruit));
    CHECK_FALSE(CoopWorld::IsFaller(kFruit));
    CHECK_FALSE(CoopWorld::IsMovable(kFruit));

    // Shot while it hangs: one break.
    WorldSync a;
    Walk(a, 1000 * kMs, {Thing(0x100, 0x11, 1, kFruit)});
    REQUIRE(Sent<proto::WorldBreak>(Walk(a, 1100 * kMs, {Thing(0x100, 0x11, 0, kFruit)})).size() == 1);

    // Our Link hit the palm: the fruit falls 4 m and goes where it lands. The fall sends nothing, its end is one break.
    // A pot that moved so near our Link would be sent as moved.
    WorldSync f;
    std::size_t breaks = 0;
    for (std::uint64_t t = 1000; t <= 1400; t += 100) {
        const float y = 6.0f - static_cast<float>(t - 1000) / 100.0f;
        const auto out = Walk(f, t * kMs, {Thing(0x200, 0x22, 1, kFruit, proto::Vec3{1.0f, y, 4.0f})});
        CHECK(Sent<proto::WorldMove>(out).empty());
        CHECK(Sent<proto::WorldPlace>(out).empty());
        CHECK_FALSE(f.MovesHere(0x200));
        breaks += Sent<proto::WorldBreak>(out).size();
    }
    for (std::uint64_t t = 1500; t < 6000; t += 100) {
        const auto out = Walk(f, t * kMs, {});
        CHECK(Sent<proto::WorldMove>(out).empty());
        breaks += Sent<proto::WorldBreak>(out).size();
    }
    CHECK(breaks == 1);

    // Another player's: life 0 written once, nothing sent back, nothing deleted when it breaks.
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x100, 0x11, 1, kFruit)});
    Walk(b, 5000 * kMs, {Thing(0x100, 0x11, 1, kFruit)});
    CHECK_FALSE(b.BreakWritten(0x100));
    b.Receive(BreakOf(0x11));
    auto out = Walk(b, 5100 * kMs, {Thing(0x100, 0x11, 1, kFruit)});
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].address == 0x100);
    CHECK(out.lives[0].life == 0);
    CHECK(out.send.empty());
    CHECK(b.BreakWritten(0x100));
    out = Walk(b, 5200 * kMs, {Thing(0x100, 0x11, 0, kFruit)});
    CHECK(out.lives.empty());
    CHECK(out.send.empty());
    CHECK(b.Removes().empty());

    // A player who comes later: gone from the palm at once, no break and no drop of its own.
    WorldSync c;
    c.Receive(BreakOf(0x11));
    out = Walk(c, 1000 * kMs, {Thing(0x100, 0x11, 1, kFruit)});
    CHECK(out.lives.empty());
    const auto gone = c.Removes();
    CHECK(std::find(gone.begin(), gone.end(), 0x100) != gone.end());
}

// census-families-rest-0152 p12 review: a thrower's moves and its break in one walk of ours still name it the mover (its
// game rolls the drop, not ours); a break in place, or one after the thing was put down, does not.
TEST_CASE("world: census p12: a throw whose moves come with its break is still its mover's") {
    const auto moved = [](bool moves, std::uint8_t mover, bool place) {
        WorldSync w;
        Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
        Walk(w, 5000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
        if (moves) {
            w.Receive(MoveOf(0x11, 5010 * kMs, 1.2f, mover));
            w.Receive(MoveOf(0x11, 5060 * kMs, 1.5f, mover));
        }
        if (place) {
            proto::WorldPlace p;
            p.scene = kScene;
            p.hash = 0x11;
            p.player_number = mover;
            p.position = {1.5f, 2.0f, 3.0f};
            w.Receive(p);
        }
        auto b = BreakOf(0x11);
        b.player_number = 1;
        w.Receive(b);
        const auto out = Walk(w, 5100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01")});
        CHECK(out.lives.size() == 1);
        CHECK(w.BreakWritten(0x100));
        return w.MovedByOther(0x100, 5100 * kMs);
    };
    CHECK(moved(true, 1, false));
    CHECK_FALSE(moved(false, 1, false));  // broken in place
    CHECK_FALSE(moved(true, 2, false));   // someone else's old moves
    CHECK_FALSE(moved(true, 1, true));    // put down first
}

// ------------------------------------------------- breakables-2

namespace {
const char* const kKey = "Obj_Dungeon_SmallKey";
const std::string kWell = "BottomOfTheWell";

WorldSync::Out WellWalk(WorldSync& w, std::uint64_t now, const std::vector<Seen>& seen) {
    return Walk(w, now, seen, kLink, 2, kWell);
}
proto::WorldBreak KeyBreak(std::uint64_t hash) { return BreakOf(hash, 0, kWell); }

bool Removed(const WorldSync& w, std::uint64_t address) {
    const auto r = w.Removes();
    return std::find(r.begin(), r.end(), address) != r.end();
}

// A store of Int flags by name hash.
class CountStore final : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, std::int32_t> values;
    std::optional<proto::FlagEntry> read(coop::host::FlagKey key) override {
        const auto it = values.find(key.hash);
        if (it == values.end()) {
            return std::nullopt;
        }
        return proto::FlagEntry(key, proto::FlagKind::int32, static_cast<std::uint32_t>(it->second));
    }
    bool write(const proto::FlagEntry& e) override {
        values[e.key.hash] = static_cast<std::int32_t>(e.value);
        return true;
    }
};
} // namespace

TEST_CASE("world: lying small keys, shifters and hammer switches by name (breakables-2)") {
    CHECK(CoopWorld::IsLyingKey(kKey));
    CHECK(CoopWorld::IsLyingKey("Obj_Dungeon_SmallKey_GerudoFortress_04"));
    CHECK_FALSE(CoopWorld::IsLyingKey("Obj_MiniGame_SmallKey"));
    CHECK_FALSE(CoopWorld::IsBreakable(kKey));  // not the enemy-style sharing
    for (const char* name : {"Obj_FireTemple_HammerDropFloor_A_01", "Obj_FireTemple_HammerDropPillar_A_01",
                             "Obj_FireTemple_HammerStair_A_01", "Obj_InsideTheDekuTree_FallingLadder_A_01",
                             "Obj_InsideTheDekuTree_FallingFloor_A_03", "Obj_ShadowTemple_FallingFloor_A_03"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsShifter(name));
        CHECK(CoopWorld::IsWorldObject(name));
    }
    // The Deku Tree's keyed floors (the slingshot room's bridge) are shifters
    // too: the others see the fall, then the key takes them (dungeon-switches).
    // The Shadow Temple's keyed one goes by its key (kept as ground).
    CHECK(CoopWorld::IsShifter("Obj_InsideTheDekuTree_FallingFloor_A_01"));
    CHECK(CoopWorld::IsShifter("Obj_InsideTheDekuTree_FallingFloor_A_02"));
    CHECK_FALSE(CoopWorld::IsShifter("Obj_ShadowTemple_FallingFloor_A_01"));
    // Capstans (block survey): turned by a pushed bar, shared as shifters, never held for the next push.
    for (const char* name : {"Obj_SpiritTemple_CapstanMirror_A_01", "Obj_ShadowTemple_Statue_A_01"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsCapstan(name));
        CHECK(CoopWorld::IsShifter(name));
        CHECK(CoopWorld::IsWorldObject(name));
        CHECK_FALSE(CoopWorld::HoldsPlace(name));
        CHECK_FALSE(CoopWorld::IsFallTaken(name));
    }
    CHECK_FALSE(CoopWorld::IsCapstan("Obj_ForestTemple_PivotedFloor_A_01"));  // by its flag (coop_pivot.h)
    CHECK_FALSE(CoopWorld::IsShifter("Obj_ForestTemple_PivotedFloor_A_01"));
    for (const char* name : {"Obj_InsideTheDekuTree_FallingFloor_A_01", "Obj_InsideTheDekuTree_FallingFloor_A_02",
                             "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_01",
                             "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsFallTaken(name));
    }
    for (const char* name : {"Obj_ShadowTemple_FallingFloor_A_01", "Obj_InsideTheDekuTree_SpiderWeb_A_01",
                             "Obj_TBox_A_02", "Obj_InsideTheDekuTree_FallingLadder_A_01"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopWorld::IsFallTaken(name));
    }
    CHECK(CoopWorld::IsFaller("Obj_HammerSwitch_A_01"));
    // The walk hands all of them to WorldSync (the pillars were missing there).
    for (const char* name : {kKey, kPillar, "Obj_HammerSwitch_A_01", "Obj_Pot_A_01", kBox}) {
        CAPTURE(name);
        CHECK(CoopWorld::IsWorldObject(name));
    }
    CHECK_FALSE(CoopWorld::IsWorldObject("Obj_TBox_A_01"));
    CHECK_FALSE(CoopWorld::IsWorldObject("Obj_LakeHrl_Ice_A_01"));  // scenery: no life, no destruction

    CHECK(CoopWorld::KeyCountOf("BottomOfTheWell") == "DungeonInfo.BottomOfTheWell.SmallKeyNum");
    CHECK(CoopWorld::KeyCountOf("ShadowTemple") == "DungeonInfo.ShadowTemple.SmallKeyNum");
    CHECK(CoopWorld::KeyCountOf("GerudoFortress_Adult") == "DungeonInfo.GerudoFortress.SmallKeyNum");
    CHECK_FALSE(CoopWorld::KeyCountOf("HyruleField_Child"));
}

TEST_CASE("world: a small key taken here goes out as a break, one taken elsewhere goes here at once") {
    // Taken here: gone next to our Link, sent after the hold, nothing given back.
    WorldSync a;
    WellWalk(a, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    std::vector<proto::WorldBreak> sent;
    WorldSync::Out out;
    for (std::uint64_t t = 1100; t <= 2500; t += 100) {
        out = WellWalk(a, t * kMs, {});
        for (const auto& b : Sent<proto::WorldBreak>(out)) {
            sent.push_back(b);
        }
        CHECK(out.give_back.empty());
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == 0x77);
    CHECK(sent[0].scene == kWell);
    // Kept (fix-small-key-edges-0143): the server keeps it after the scene empties.
    CHECK(sent[0].flags == proto::world_break::kept);

    // Taken elsewhere while ours lies there: deleted on the next walk, no wait.
    WorldSync b;
    WellWalk(b, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    b.Receive(KeyBreak(0x77));
    out = WellWalk(b, 1100 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    CHECK(Removed(b, 0x100));
    CHECK(out.give_back.empty());
    CHECK(out.lives.empty());
    // Our delete makes it leave next to our Link: that is not our take.
    for (std::uint64_t t = 1200; t <= 3000; t += 100) {
        out = WellWalk(b, t * kMs, {});
        CHECK(Sent<proto::WorldBreak>(out).empty());
        CHECK(out.give_back.empty());
    }

    // A game that loads the room after the take: its key goes too.
    WorldSync c;
    c.Receive(KeyBreak(0x77));
    WellWalk(c, 5000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    CHECK(Removed(c, 0x100));
}

TEST_CASE("world: both players take the same small key at once: one key goes back, once") {
    // (1) Ours went out first, theirs came after: the server keeps the first
    // break only and relayed theirs, so theirs was first. One key back.
    WorldSync a;
    WellWalk(a, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    bool sent = false;
    for (std::uint64_t t = 1100; t <= 2500; t += 100) {
        sent = sent || !Sent<proto::WorldBreak>(WellWalk(a, t * kMs, {})).empty();
    }
    REQUIRE(sent);
    a.Receive(KeyBreak(0x77));
    auto out = WellWalk(a, 2600 * kMs, {});
    REQUIRE(out.give_back.size() == 1);
    CHECK(out.give_back[0] == "DungeonInfo.BottomOfTheWell.SmallKeyNum");
    a.Receive(KeyBreak(0x77));  // a repeat changes nothing
    CHECK(WellWalk(a, 2700 * kMs, {}).give_back.empty());

    // (2) Theirs comes while ours waits out the hold: ours is never sent, one key back.
    WorldSync b;
    WellWalk(b, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    WellWalk(b, 1100 * kMs, {});
    WellWalk(b, 1200 * kMs, {});  // gone two walks: held as a take
    b.Receive(KeyBreak(0x77));
    out = WellWalk(b, 1300 * kMs, {});
    REQUIRE(out.give_back.size() == 1);
    for (std::uint64_t t = 1400; t <= 3000; t += 100) {
        out = WellWalk(b, t * kMs, {});
        CHECK(Sent<proto::WorldBreak>(out).empty());
        CHECK(out.give_back.empty());
    }

    // (3) Theirs comes when our key has just left the walk (one walk missed).
    WorldSync c;
    WellWalk(c, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    WellWalk(c, 1100 * kMs, {});
    c.Receive(KeyBreak(0x77));
    out = WellWalk(c, 1200 * kMs, {});
    CHECK(out.give_back.size() == 1);

    // (4) A key far from our Link that leaves the walk was not ours to take.
    WorldSync d;
    const proto::Vec3 far{1.0f, 2.0f, 40.0f};
    WellWalk(d, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey, far)});
    WellWalk(d, 1100 * kMs, {});
    d.Receive(KeyBreak(0x77));
    CHECK(WellWalk(d, 1200 * kMs, {}).give_back.empty());
}

TEST_CASE("world: a lying key taken, the scene emptied, a new entrant: gone there, the count rose once") {
    // fix-small-key-edges-0143. The taker's break is kept; the server replays a kept break to whoever enters
    // later, also after the scene was empty (session_test "kept breaks ..."). Shadow Temple: its key has no Bool.
    const std::string shadow = "ShadowTemple";
    WorldSync taker;
    Walk(taker, 1000 * kMs, {Thing(0x100, 0x99, std::nullopt, kKey)}, kLink, 1, shadow);
    std::vector<proto::WorldBreak> sent;
    std::size_t back = 0;
    for (std::uint64_t t = 1100; t <= 2500; t += 100) {
        const auto out = Walk(taker, t * kMs, {}, kLink, 1, shadow);
        for (const auto& b : Sent<proto::WorldBreak>(out)) {
            sent.push_back(b);
        }
        back += out.give_back.size();
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].flags == proto::world_break::kept);
    CHECK(back == 0);  // the taker keeps its +1

    // Later, a game that enters the emptied scene gets the kept break replayed: its key goes, nothing back.
    WorldSync entrant;
    proto::WorldBreak replayed = sent[0];
    replayed.player_number = 1;
    entrant.Receive(replayed);
    for (std::uint64_t t = 9000; t <= 12000; t += 100) {
        const auto out = Walk(entrant, t * kMs, {Thing(0x200, 0x99, std::nullopt, kKey)}, kLink, 2, shadow);
        CHECK(out.give_back.empty());
        CHECK(Sent<proto::WorldBreak>(out).empty());
    }
    CHECK(Removed(entrant, 0x200));
}

TEST_CASE("world: two takers of one kept lying key both hear the other: only the higher number gives back") {
    // The server relays a repeated kept break too, so each taker gets the other's. Player 2 gives one back,
    // player 1 keeps its key: the count rose once.
    auto take = [](WorldSync& w, std::uint8_t self) {
        WellWalk(w, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
        bool sent = false;
        for (std::uint64_t t = 1100; t <= 2500; t += 100) {
            sent = sent || !Sent<proto::WorldBreak>(Walk(w, t * kMs, {}, kLink, self, kWell)).empty();
        }
        REQUIRE(sent);
    };
    WorldSync one, two;
    take(one, 1);
    take(two, 2);
    proto::WorldBreak from_one = BreakOf(0x77, proto::world_break::kept, kWell);
    from_one.player_number = 1;
    proto::WorldBreak from_two = from_one;
    from_two.player_number = 2;
    two.Receive(from_one);
    one.Receive(from_two);
    const auto out_two = Walk(two, 2600 * kMs, {}, kLink, 2, kWell);
    const auto out_one = Walk(one, 2600 * kMs, {}, kLink, 1, kWell);
    CHECK(out_two.give_back.size() == 1);
    CHECK(out_one.give_back.empty());
    two.Receive(from_one);  // a repeat changes nothing
    CHECK(Walk(two, 2700 * kMs, {}, kLink, 2, kWell).give_back.empty());
}

TEST_CASE("world: a key given back lowers the dungeon's count by one, never below 0") {
    const std::uint32_t hash = proto::flag_hash("DungeonInfo.BottomOfTheWell.SmallKeyNum");
    CountStore game;
    game.values[hash] = 2;
    const std::string count = *CoopWorld::KeyCountOf(kWell);
    const std::string line = CoopWorld::GiveBack(game, count);
    CHECK(game.values[hash] == 1);
    CHECK(line.find("2 -> 1") != std::string::npos);
    game.values[hash] = 0;
    CoopWorld::GiveBack(game, count);
    CHECK(game.values[hash] == 0);
    CHECK(CoopWorld::GiveBack(game, "").find("no count") != std::string::npos);

    // The queue between the threads.
    CoopWorld::QueueGiveBack("ShadowTemple");
    CoopWorld::QueueGiveBack("BottomOfTheWell");
    CHECK(CoopWorld::TakeGiveBacks() == std::vector<std::string>{"ShadowTemple", "BottomOfTheWell"});
    CHECK(CoopWorld::TakeGiveBacks().empty());
}

namespace {
const char* const kLadder = "Obj_InsideTheDekuTree_FallingLadder_A_01";
// Turned `angle` radians about x.
Seen Tipped(std::uint64_t address, std::uint64_t hash, const char* name, float angle,
            proto::Vec3 at = {1.0f, 2.0f, 3.0f}) {
    Seen s = Thing(address, hash, std::nullopt, name, at);
    const float c = std::cos(angle), n = std::sin(angle);
    s.rotation = CoopObjects::Mat3{1, 0, 0, 0, c, -n, 0, n, c};
    return s;
}
} // namespace

TEST_CASE("world: a shifter that only turns is sent where it rests, and held there in the others") {
    // Ours: the ladder tips over on its foot (no move), 10 m off (a slingshot shot).
    WorldSync a;
    const proto::Vec3 link{1.0f, 2.0f, 13.0f};
    Walk(a, 1000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)}, link);
    std::vector<proto::WorldPlace> places;
    for (int i = 1; i <= 15; ++i) {
        const float angle = std::min(1.5f, 0.3f * static_cast<float>(i));
        const auto out = Walk(a, static_cast<std::uint64_t>(1000 + 100 * i) * kMs,
                              {Tipped(0x100, 0x31, kLadder, angle)}, link);
        for (const auto& p : Sent<proto::WorldPlace>(out)) {
            places.push_back(p);
        }
        for (const auto& v : Sent<proto::WorldMove>(out)) {
            CHECK(v.flags == 0);  // never "carried"
        }
    }
    REQUIRE(places.size() == 1);
    CHECK(places[0].hash == 0x31);
    // Its place's turn is the tipped one (about x by 1.5).
    CHECK(std::abs(places[0].rotation[0]) == doctest::Approx(std::sin(0.75f)).epsilon(0.01));

    // A box that only turns is no move (shifters only).
    WorldSync box;
    Walk(box, 1000 * kMs, {Tipped(0x100, 0x50, kBox, 0.0f)});
    CHECK(Walk(box, 1100 * kMs, {Tipped(0x100, 0x50, kBox, 0.5f)}).send.empty());

    // Theirs: put where it rests and held there long after (the game would put it back).
    WorldSync b;
    Walk(b, 1000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)});
    b.Receive(places[0]);
    Walk(b, 2000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)});
    for (std::uint64_t t = 2100; t <= 20000; t += 1000) {
        CHECK(Walk(b, t * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)}).send.empty());
        std::vector<CoopObjects::PoseWrite> poses;
        b.Poses(t * kMs, poses);
        REQUIRE(poses.size() == 1);
        CHECK(poses[0].address == 0x100);
        REQUIRE(poses[0].rotation);
        CHECK((*poses[0].rotation)[4] == doctest::Approx(std::cos(1.5f)).epsilon(0.01));
    }

    // A game that loads the room later gets the server's place: held as well.
    WorldSync c;
    c.Receive(places[0]);
    Walk(c, 1000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)});
    Walk(c, 9000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    c.Poses(9000 * kMs, poses);
    CHECK(poses.size() == 1);
}

TEST_CASE("world: a shifter hit from across the room is sent, a box that far is not ours (issue 176)") {
    // Issue 176: the slingshot room's eye is shot from the chest ledge, 17 m from
    // the ladder; the ladder only fell for the shooter.
    const proto::Vec3 ledge{1.0f, 2.0f, 20.0f};  // 17 m from {1, 2, 3}
    WorldSync a;
    Walk(a, 1000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)}, ledge);
    bool sent = false;
    for (int i = 1; i <= 15; ++i) {
        const float angle = std::min(1.5f, 0.3f * static_cast<float>(i));
        const auto out = Walk(a, static_cast<std::uint64_t>(1000 + 100 * i) * kMs,
                              {Tipped(0x100, 0x31, kLadder, angle)}, ledge);
        sent = sent || !out.send.empty();
    }
    CHECK(sent);
    // The bridge's keyed floor sinks 17 m off: sent too.
    const char* bridge = "Obj_InsideTheDekuTree_FallingFloor_A_01";
    WorldSync f;
    Walk(f, 1000 * kMs, {Thing(0x200, 0x51, std::nullopt, bridge)}, ledge);
    const auto fell = Walk(f, 1100 * kMs, {Thing(0x200, 0x51, std::nullopt, bridge, {1.0f, 1.0f, 3.0f})}, ledge);
    CHECK_FALSE(Sent<proto::WorldMove>(fell).empty());
    // Beyond 40 m: not ours.
    WorldSync far;
    const proto::Vec3 away{1.0f, 2.0f, 50.0f};
    Walk(far, 1000 * kMs, {Tipped(0x100, 0x31, kLadder, 0.0f)}, away);
    CHECK(Walk(far, 1100 * kMs, {Tipped(0x100, 0x31, kLadder, 0.6f)}, away).send.empty());
    // A box moved 17 m from our Link is not ours to send (another game moves it).
    WorldSync box;
    Walk(box, 1000 * kMs, {Thing(0x300, 0x61, std::nullopt, kBox)}, ledge);
    CHECK(Walk(box, 1100 * kMs, {Thing(0x300, 0x61, std::nullopt, kBox, {1.5f, 2.0f, 3.0f})}, ledge).send.empty());
}

TEST_CASE("world: a hammer drop floor that sinks is sent and held, a hammer switch is pressed by life 0") {
    const char* floor = "Obj_FireTemple_HammerDropFloor_A_01";
    WorldSync a;
    Walk(a, 1000 * kMs, {Thing(0x100, 0x41, std::nullopt, floor)});
    std::vector<proto::WorldPlace> places;
    for (int i = 1; i <= 12; ++i) {
        const float y = std::max(0.0f, 2.0f - 0.5f * static_cast<float>(i));
        const auto out = Walk(a, static_cast<std::uint64_t>(1000 + 100 * i) * kMs,
                              {Thing(0x100, 0x41, std::nullopt, floor, {1.0f, y, 3.0f})});
        for (const auto& p : Sent<proto::WorldPlace>(out)) {
            places.push_back(p);
        }
    }
    REQUIRE(places.size() == 1);
    CHECK(places[0].position[1] == doctest::Approx(0.0f));

    // The switch: another player's press writes life 0, it is never deleted.
    const char* sw = "Obj_HammerSwitch_A_01";
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x200, 0x42, 1, sw)});
    Walk(b, 5000 * kMs, {Thing(0x200, 0x42, 1, sw)});
    b.Receive(BreakOf(0x42));
    const auto out = Walk(b, 5100 * kMs, {Thing(0x200, 0x42, 1, sw)});
    REQUIRE(out.lives.size() == 1);
    CHECK(out.lives[0].life == 0);
    for (std::uint64_t t = 5200; t < 9000; t += 100) {
        Walk(b, t * kMs, {Thing(0x200, 0x42, 0, sw)});
    }
    CHECK(b.Removes().empty());
}

// ------------------------------------------------- Gold Skulltula tokens (#89)

namespace {
const char* const kGold = "Enemy_Skulltula_Gold";
const char* const kToken = "Obj_Token_Gold";
const std::string kGrave = "Spot_GraveYard";
constexpr std::uint64_t kGoldHash = 0xf2e27d6a27026acfULL;
const proto::Vec3 kGoldAt{1.0f, 3.0f, 3.0f};  // on a wall one metre up

WorldSync::Out GraveWalk(WorldSync& w, std::uint64_t now, const std::vector<Seen>& seen,
                         const std::string& scene = kGrave) {
    return Walk(w, now, seen, kLink, 2, scene);
}
Seen Token(std::uint64_t address, proto::Vec3 at = {1.0f, 2.5f, 3.0f}) {
    return Thing(address, 0, std::nullopt, kToken, at);  // made by the game: no placement
}
} // namespace

TEST_CASE("world: a Gold Skulltula's token is known by its Skulltula, taken here it goes out once") {
    CHECK(CoopWorld::IsGoldToken(kToken));
    CHECK(CoopWorld::IsWorldObject(kToken));
    CHECK_FALSE(CoopWorld::IsGoldToken(kGold));
    CHECK(CoopWorld::TokenId(kGoldHash) != kGoldHash);
    CHECK(CoopWorld::TokenId(kGoldHash) != 0);

    WorldSync a;
    GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    // It dies; the game makes the token where it was.
    GraveWalk(a, 1100 * kMs, {Token(0x200)});
    std::vector<proto::WorldBreak> sent;
    for (std::uint64_t t = 1200; t <= 2700; t += 100) {
        const auto out = GraveWalk(a, t * kMs, {});
        for (const auto& b : Sent<proto::WorldBreak>(out)) {
            sent.push_back(b);
        }
        CHECK(out.give_back.empty());
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == CoopWorld::TokenId(kGoldHash));
}

TEST_CASE("world: a token taken elsewhere is deleted here, and no key is written from the guess") {
    WorldSync b;
    GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(b, 1100 * kMs, {Token(0x200)});  // the kill was shared: our copy left a token too
    proto::WorldBreak taken = BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave);
    taken.position = {1.0f, 2.5f, 3.0f};
    b.Receive(taken);
    auto out = GraveWalk(b, 1200 * kMs, {Token(0x200)});
    CHECK(Removed(b, 0x200));
    // The placement key is the game's to write at the pickup; this side never
    // writes it, or a wrong guess would take a second Skulltula away (issue 89).
    CHECK(out.give_back.empty());
    for (std::uint64_t t = 1300; t <= 3000; t += 100) {
        out = GraveWalk(b, t * kMs, {});
        CHECK(Sent<proto::WorldBreak>(out).empty());  // our delete is not our take
        CHECK(out.give_back.empty());
    }

    // B leaves and comes back: no Skulltula now, the game makes the token again
    // at the same spot; the server's replay of the scene's breaks deletes it.
    GraveWalk(b, 4000 * kMs, {}, "KakarikoVillage_Child");
    b.Receive(taken);  // the server replays the scene's breaks on entering
    GraveWalk(b, 5000 * kMs, {Token(0x300, {1.2f, 2.5f, 3.0f})});
    CHECK(Removed(b, 0x300));

    // A token that turns up far from any known Skulltula or token spot is left alone.
    WorldSync c;
    GraveWalk(c, 1000 * kMs, {Token(0x400, {40.0f, 2.0f, 3.0f})});
    for (std::uint64_t t = 1100; t <= 2500; t += 100) {
        CHECK(Sent<proto::WorldBreak>(GraveWalk(c, t * kMs, {})).empty());
    }
}

TEST_CASE("world: a token is deleted by the place the break names, whatever id the two games picked") {
    // The two games' distance guesses can name different Skulltulas for the
    // same token. The token still goes: an id nobody here knows is no reason
    // to leave it standing, or it is taken a second time (issue 89).
    WorldSync b;
    GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(b, 1100 * kMs, {Token(0x200)});  // where the Skulltula died: its id here
    proto::WorldBreak elsewhere = BreakOf(0x0123456789abcdefull, 0, kGrave);  // an id of no Skulltula here
    elsewhere.position = {1.0f, 2.5f, 3.0f};
    b.Receive(elsewhere);
    GraveWalk(b, 1200 * kMs, {Token(0x200)});
    CHECK(Removed(b, 0x200));
    // A break whose place holds no token of ours deletes nothing nearby.
    WorldSync d;
    GraveWalk(d, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(d, 1100 * kMs, {Token(0x500)});
    proto::WorldBreak far = BreakOf(0x0123456789abcdefull, 0, kGrave);
    far.position = {40.0f, 2.5f, 3.0f};
    d.Receive(far);
    GraveWalk(d, 1200 * kMs, {Token(0x500)});
    CHECK_FALSE(Removed(d, 0x500));
}

TEST_CASE("world: a key that goes 1 with no break at all still takes the Skulltula and its token away") {
    // Issue 89, 2026-11-17: 4090 killed and took a token in one run. The token
    // lived less than one walk, so the world sync never saw it and no break
    // went out; ROGX kept a token and counted it a second time (41 -> 42).
    // The placement key is what crosses every game, so the key alone is enough.
    WorldSync w;
    GraveWalk(w, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(w, 1100 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt),
                             Token(0x200)});  // dead, its token made (and about to be taken)
    // The key is 1 now, no break was ever sent: the token goes with it.
    w.TakenKey(kGoldHash);
    GraveWalk(w, 1200 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt), Token(0x200)});
    CHECK(Removed(w, 0x200));
    // The Skulltula goes too, so a room loaded again has neither.
    CHECK(w.Removes().size() >= 1);
    // A token the game makes later (its own copy died after the key came) is
    // taken away as the walk sees it, without another key check.
    GraveWalk(w, 1300 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt)});
    GraveWalk(w, 1400 * kMs, {Token(0x300, {1.0f, 2.5f, 3.0f})});
    CHECK(Removed(w, 0x300));
    // A token far from that place and with no matching id is left alone.
    GraveWalk(w, 1500 * kMs, {Token(0x400, {40.0f, 2.0f, 3.0f})});
    CHECK_FALSE(Removed(w, 0x400));
}

TEST_CASE("world: a randomizer seed's Gold Skulltula drop is its token (audit-rando-coop-locations-0152)") {
    // OOTRR shuffle_skulltulas: the Skulltula drops "<pickup>_GS" (or a hanging "_GH") in place of its
    // token; only its pick-up saves the Skulltula. Before, only
    // "Obj_Token_Gold" was a token here, so another game's copy of a seed item stayed and was taken twice.
    CHECK(CoopWorld::IsGoldToken("Obj_Rupee_Red_GS"));
    CHECK(CoopWorld::IsGoldToken("Obj_Hookshot_GS"));
    CHECK(CoopWorld::IsGoldToken("Obj_Heart_Piece_GH"));
    CHECK_FALSE(CoopWorld::IsGoldToken("Obj_Token_Gold_Fall"));  // a pot's token, no Skulltula's
    CHECK(CoopWorld::IsSeedGoldDrop("Obj_Token_Gold_GS"));
    CHECK_FALSE(CoopWorld::IsSeedGoldDrop("Obj_Token_Gold"));
    CHECK_FALSE(CoopWorld::IsGoldToken("Obj_GS"));
    CHECK_FALSE(CoopWorld::IsGoldToken("Enemy_Skulltula_Gold_GS"));
    CHECK_FALSE(CoopWorld::IsGoldToken("Obj_Rupee_Red"));
    CHECK_FALSE(CoopWorld::IsGoldToken("Obj_Heart_Piece"));

    const char* const kDrop = "Obj_Hookshot_GS";
    const proto::Vec3 at{1.0f, 2.5f, 3.0f};
    {   // A takes it: its taking goes out once, under the Skulltula's token id.
        WorldSync a;
        GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        const auto first = GraveWalk(a, 1100 * kMs, {Thing(0x200, 0, std::nullopt, kDrop, at)});
        bool said = false;
        for (const auto& n : first.notes) {
            said = said || n.find("randomizer: Obj_Hookshot_GS is a Gold Skulltula's seed item") != std::string::npos;
        }
        CHECK(said);
        std::vector<proto::WorldBreak> sent;
        for (std::uint64_t t = 1200; t <= 2700; t += 100) {
            for (const auto& b : Sent<proto::WorldBreak>(GraveWalk(a, t * kMs, {}))) {
                sent.push_back(b);
            }
        }
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].hash == CoopWorld::TokenId(kGoldHash));
    }
    {   // One we deleted ourselves with nothing saved (coop_gs_item.h, the NET): not taken, nothing sent, and the
        // Skulltula's next item stays (design-rando-ammo-no-room-0152).
        WorldSync a;
        GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        GraveWalk(a, 1100 * kMs, {Thing(0x200, 0, std::nullopt, kDrop, at)});
        a.NotTaken(0x200);
        a.NotTaken(0x999);  // (not known: nothing)
        for (std::uint64_t t = 1200; t <= 2700; t += 100) {
            CHECK(Sent<proto::WorldBreak>(GraveWalk(a, t * kMs, {})).empty());
        }
        GraveWalk(a, 20000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        GraveWalk(a, 20100 * kMs, {Thing(0x300, 0, std::nullopt, kDrop, at)});
        CHECK_FALSE(Removed(a, 0x300));
    }
    {   // B's own copy (its Skulltula's shared death made one there too) goes on A's break.
        WorldSync b;
        GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        GraveWalk(b, 1100 * kMs, {Thing(0x200, 0, std::nullopt, kDrop, at)});
        proto::WorldBreak taken = BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave);
        taken.position = at;
        b.Receive(taken);
        GraveWalk(b, 1200 * kMs, {Thing(0x200, 0, std::nullopt, kDrop, at)});
        CHECK(Removed(b, 0x200));
    }
    {   // The key alone (no break seen: a pick-up within one walk) takes B's copy away too.
        WorldSync b;
        GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        GraveWalk(b, 1100 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt), Thing(0x200, 0, std::nullopt, kDrop, at)});
        b.TakenKey(kGoldHash);
        GraveWalk(b, 1200 * kMs, {Thing(0x200, 0, std::nullopt, kDrop, at)});
        CHECK(Removed(b, 0x200));
    }
}

TEST_CASE("world: a new session forgets what the last save took (review of #257)") {
    // A player reconnects and loads a different save: the taken sets of the
    // session before must not delete the Gold Skulltulas that save never took
    // (Reset skips them otherwise).
    WorldSync w;
    GraveWalk(w, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(w, 1100 * kMs, {Token(0x200)});
    w.TakenKey(kGoldHash);
    GraveWalk(w, 1200 * kMs, {});
    CHECK(w.IsSkulltulaTaken(kGoldHash));
    CHECK(w.IsTokenTaken(CoopWorld::TokenId(kGoldHash)));

    w.Reset();  // the session ended (or a new save was loaded)
    CHECK_FALSE(w.IsSkulltulaTaken(kGoldHash));
    CHECK_FALSE(w.IsTokenTaken(CoopWorld::TokenId(kGoldHash)));

    // The next session's save never took it: it is made and stays.
    GraveWalk(w, 2000 * kMs, {Thing(0x300, kGoldHash, 1, kGold, kGoldAt), Token(0x400)});
    for (std::uint64_t t = 2100; t <= 5000; t += 100) {
        const auto out = GraveWalk(w, t * kMs,
                                   {Thing(0x300, kGoldHash, 1, kGold, kGoldAt), Token(0x400)});
        CHECK(Sent<proto::WorldBreak>(out).empty());
        CHECK_FALSE(Removed(w, 0x300));
    }
}

TEST_CASE("world: a lying small key the group has taken is never 'back' either (review of #257)") {
    // Lying small keys have no 64-bit flag, so a reloaded room makes them again
    // in a game whose flag the take never set; "it came back, so the break was
    // a lie" would undo the take for everyone and it could be taken twice.
    const char* lying = "Obj_Dungeon_SmallKey_A_01";
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, std::nullopt, lying)});
    Walk(w, 1100 * kMs, {});                      // gone next to Link: a break
    for (std::uint64_t t = 1200; t <= 4000; t += 100) {
        Walk(w, t * kMs, {});
    }
    // The room reloads and the game makes the key again.
    for (std::uint64_t t = 5000; t <= 9000; t += 500) {
        const auto out = Walk(w, t * kMs, {Thing(0x300, 0x11, std::nullopt, lying)});
        CHECK(Sent<proto::WorldBreak>(out).empty());   // never "restored"
    }
}

TEST_CASE("world: a token the group has taken is never 'back' (issue 89, the Zora River double)") {
    // Player test, 2026-11-17: ZoraRiver_Adult's Gold Skulltula was killed and
    // its token taken (44). Out and back in, the game made the Skulltula again
    // (it reads the placement key only when it places actors), the "it came
    // back, so the break was a lie" rule undid the take, and the token counted
    // a second time (45). A taken token's actor must never be restored.
    WorldSync w;
    GraveWalk(w, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(w, 1100 * kMs, {Token(0x200)});
    GraveWalk(w, 1200 * kMs, {});  // taken: the Skulltula and its token go
    w.TakenKey(kGoldHash);
    GraveWalk(w, 1300 * kMs, {});
    // The room loads again and the game makes both actors again.
    for (std::uint64_t t = 5000; t <= 9000; t += 500) {
        const auto out = GraveWalk(w, t * kMs,
                                   {Thing(0x300, kGoldHash, 1, kGold, kGoldAt), Token(0x400)});
        CHECK(Sent<proto::WorldBreak>(out).empty());  // never "restored"
    }
    // Both are gone (removed) rather than restored: the walk asked for their
    // deletion, and nothing went out to undo the take.
    CHECK(w.Removes().size() >= 1);
    CHECK(w.IsSkulltulaTaken(kGoldHash));
    CHECK(w.IsTokenTaken(CoopWorld::TokenId(kGoldHash)));
}

TEST_CASE("world: both players take the same token at once: one token goes back") {
    WorldSync a;
    GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(a, 1100 * kMs, {Token(0x200)});
    GraveWalk(a, 1200 * kMs, {});
    GraveWalk(a, 1300 * kMs, {});  // taken: held
    a.Receive(BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave));
    const auto out = GraveWalk(a, 1400 * kMs, {});
    REQUIRE(out.give_back.size() == 1);
    CHECK(out.give_back[0] == CoopWorld::kTokenCount);
    for (std::uint64_t t = 1500; t <= 3000; t += 100) {
        CHECK(Sent<proto::WorldBreak>(GraveWalk(a, t * kMs, {})).empty());
    }
}

TEST_CASE("world: a seed's token out of a pot next to a taken Gold Skulltula stays (audit-rando-coop-locations-0152)") {
    WorldSync w;
    GraveWalk(w, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    w.TakenKey(kGoldHash);
    GraveWalk(w, 1100 * kMs, {});
    const auto pot = Thing(0x300, 0, std::nullopt, "Obj_Token_Gold_Fall", kGoldAt);
    GraveWalk(w, 1200 * kMs, {pot});
    CHECK_FALSE(Removed(w, 0x300));
    // And its pick-up is no Skulltula's: nothing goes out for it.
    for (std::uint64_t t = 1300; t <= 2700; t += 100) {
        CHECK(Sent<proto::WorldBreak>(GraveWalk(w, t * kMs, {})).empty());
    }
}

TEST_CASE("world: both take a seed's Gold Skulltula item at once: only a token gives a count back "
          "(audit-rando-coop-locations-0152)") {
    // A Hookshot raised no token count: giving a token back for it took one from the group.
    const auto race = [](const char* drop) {
        WorldSync a;
        const proto::Vec3 at{1.0f, 2.5f, 3.0f};
        GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        GraveWalk(a, 1100 * kMs, {Thing(0x200, 0, std::nullopt, drop, at)});
        GraveWalk(a, 1200 * kMs, {});
        GraveWalk(a, 1300 * kMs, {});  // taken: held
        a.Receive(BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave));
        return GraveWalk(a, 1400 * kMs, {}).give_back;
    };
    CHECK(race("Obj_Hookshot_GS").empty());
    CHECK(race("Obj_Heart_Piece_GH").empty());
    const auto back = race("Obj_Token_Gold_GS");
    REQUIRE(back.size() == 1);
    CHECK(back[0] == CoopWorld::kTokenCount);
}

TEST_CASE("world: a token's count is given back once, and its placement key is the game's") {
    const std::uint32_t tokens = proto::flag_hash(CoopWorld::kTokenCount);
    CountStore game;
    game.values[tokens] = 5;
    CHECK(CoopWorld::GiveBack(game, CoopWorld::kTokenCount).find("5 -> 4") != std::string::npos);
    CHECK(game.values[tokens] == 4);
    // The placement key is never written by this side (issue 89, 2026-11-16):
    // a guessed id would set a second Skulltula's key and take it away for
    // good. What the two games share is the count above; the key itself comes
    // from the game that took the token, through the flag list.
    CHECK(CoopWorld::IsGoldSkulltulaKey(kGoldHash));
    CHECK_FALSE(CoopWorld::IsGoldSkulltulaKey(0x1234567890abcdefull));
    // skulltula-0118: either of a placement's two keys names it (a token pickup
    // sets the key and its twin, bit 1 flipped); nothing else does. kGoldHash ends in
    // ...acf (bit 1 set): its twin is key - 2, key + 2 is nothing (fix-token-key-refused-0143).
    CHECK(CoopWorld::GoldPlacementOfKey(kGoldHash) == kGoldHash);
    CHECK(CoopWorld::GoldPlacementOfKey(kGoldHash - 2) == kGoldHash);
    CHECK(CoopWorld::GoldPlacementOfKey(kGoldHash + 2) == 0);
    CHECK(CoopWorld::GoldPlacementOfKey(kGoldHash + 1) == 0);
    CHECK(CoopWorld::GoldPlacementOfKey(0) == 0);
    CHECK(CoopWorld::GoldPlacementOfKey(1) == 0);
    CHECK(CoopWorld::GoldPlacementOfKey(0x1234567890abcdefull) == 0);
}

TEST_CASE("world: a pillar that does not fall on life 0 is written 10 times, then one line, then left (breakables)") {
    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    b.Receive(BreakOf(0x11));
    int writes = 0;
    int gave_up = 0;
    for (std::uint64_t t = 5000; t < 40000; t += 100) {
        const auto out = Walk(b, t * kMs, {Thing(0x100, 0x11, 1, kPillar)});  // never falls
        writes += static_cast<int>(out.lives.size());
        for (const auto& line : out.notes) {
            if (line.find("did not fall on life 0") != std::string::npos) ++gave_up;
        }
        CHECK(out.send.empty());
    }
    CHECK(writes == WorldSync::kFallerTries);
    CHECK(gave_up == 1);
    CHECK(b.Removes().empty());
}

TEST_CASE("world: a small key still on the walk but lifted next to our Link when theirs comes: one back") {
    // Review of breakables-2: B is picking the key up (the game lifts it to
    // Link's hands) when A's break arrives; B's count rises too.
    WorldSync b;
    WellWalk(b, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    WellWalk(b, 1100 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey, {1.0f, 2.6f, 3.0f})});  // lifted 0.6 m
    b.Receive(KeyBreak(0x77));
    auto out = WellWalk(b, 1200 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey, {1.0f, 2.7f, 3.0f})});
    REQUIRE(out.give_back.size() == 1);
    CHECK(out.give_back[0] == "DungeonInfo.BottomOfTheWell.SmallKeyNum");
    for (std::uint64_t t = 1300; t <= 3000; t += 100) {
        out = WellWalk(b, t * kMs, {});
        CHECK(out.give_back.empty());
        CHECK(Sent<proto::WorldBreak>(out).empty());
    }

    // Lying where it was, next to our Link: not being taken, nothing back.
    WorldSync c;
    WellWalk(c, 1000 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey)});
    c.Receive(KeyBreak(0x77));
    out = WellWalk(c, 1100 * kMs, {Thing(0x100, 0x77, std::nullopt, kKey, {1.0f, 2.1f, 3.0f})});
    CHECK(out.give_back.empty());
    CHECK(Removed(c, 0x100));
}

TEST_CASE("world: a falling floor with no AI settles at another game's place, it is not held for good") {
    const char* floor = "Obj_InsideTheDekuTree_FallingFloor_A_03";
    CHECK(CoopWorld::IsShifter(floor));
    CHECK_FALSE(CoopWorld::HoldsPlace(floor));
    CHECK_FALSE(CoopWorld::HoldsPlace("Obj_ShadowTemple_FallingFloor_A_03"));
    CHECK(CoopWorld::HoldsPlace(kLadder));
    CHECK(CoopWorld::HoldsPlace("Obj_FireTemple_HammerDropPillar_A_01"));

    WorldSync b;
    Walk(b, 1000 * kMs, {Thing(0x100, 0x61, std::nullopt, floor)});
    b.Receive(PlaceOf(0x61, 1.0f));
    Walk(b, 2000 * kMs, {Thing(0x100, 0x61, std::nullopt, floor)});
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(2100 * kMs, poses);
    CHECK(poses.size() == 1);  // put there
    Walk(b, 3000 * kMs, {Thing(0x100, 0x61, std::nullopt, floor)});
    poses.clear();
    b.Poses(3000 * kMs, poses);
    CHECK(poses.empty());  // then left to the game
}

// Issue 147: a block another game pushed keeps its old rest place in its own
// memory; the follower gives the glue a fix, and the base anchor is moved.
TEST_CASE("world: a block another player pushed asks for its old rest place to be rewritten (issue 147)") {
    CHECK(CoopWorld::IsBlockAnchor("Obj_MovableBox_BasePosAnchor"));
    CHECK_FALSE(CoopWorld::IsMovable("Obj_MovableBox_BasePosAnchor"));
    CHECK_FALSE(CoopWorld::IsBlockAnchor(kBox));
    const auto anchor = [](proto::Vec3 at) {
        return Thing(0x900, 0, std::nullopt, "Obj_MovableBox_BasePosAnchor", at);
    };
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox), anchor({1.0f, 2.0f, 3.0f})});
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.0f));
    w.Receive(MoveOf(0x50, 2100 * kMs, 2.0f));
    auto out = Walk(w, 2100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox), anchor({1.0f, 2.0f, 3.0f})});
    CHECK(out.blocks.empty());  // still moving
    w.Receive(PlaceOf(0x50, 2.5f));
    Walk(w, 2300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.0f, 2.0f, 3.0f}), anchor({1.0f, 2.0f, 3.0f})});
    CHECK(Walk(w, 2700 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f}),
                               anchor({1.0f, 2.0f, 3.0f})}).blocks.empty());  // held at its rest
    out = Walk(w, 2900 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f}), anchor({1.0f, 2.0f, 3.0f})});
    REQUIRE(out.blocks.size() == 1);
    const auto& fix = out.blocks[0];
    CHECK(fix.address == 0x100);
    CHECK(fix.hash == 0x50);
    CHECK(fix.from[0] == doctest::Approx(1.0f));
    CHECK(fix.to[0] == doctest::Approx(2.5f));
    CHECK(fix.anchor == 0x900);
    // The anchor is put at the new rest place for a while, then let be.
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(3000 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].address == 0x900);
    CHECK(poses[0].position[0] == doctest::Approx(2.5f));
    CHECK_FALSE(poses[0].rotation);
    Walk(w, 4000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f}), anchor({2.5f, 2.0f, 3.0f})});
    poses.clear();
    w.Poses(4000 * kMs, poses);
    CHECK(poses.empty());
    // Once only; and our own push next makes none.
    CHECK(Walk(w, 4100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f})}).blocks.empty());
    out = Walk(w, 6000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})}, proto::Vec3{3.0f, 2.0f, 4.0f});
    CHECK(Sent<proto::WorldMove>(out).size() == 1);
    CHECK(out.blocks.empty());
    out = Walk(w, 6600 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})}, proto::Vec3{3.0f, 2.0f, 4.0f});
    CHECK(Sent<proto::WorldPlace>(out).size() == 1);
    CHECK(out.blocks.empty());
}

// Row 175: one remote push of a block, from where it rests now to `to`; the
// walk that gives the block fix (with `others` in every walk) is returned.
WorldSync::Out FollowPush(WorldSync& w, std::uint64_t t0_ms, std::uint64_t address, std::uint64_t hash, float from,
                          float to, const std::vector<Seen>& others) {
    const auto with = [&](float x) {
        std::vector<Seen> seen = others;
        seen.push_back(Thing(address, hash, std::nullopt, kBox, {x, 2.0f, 3.0f}));
        return seen;
    };
    w.Receive(MoveOf(hash, (t0_ms + 1000) * kMs, from + 0.5f * (to - from)));
    Walk(w, (t0_ms + 1100) * kMs, with(from));
    w.Receive(PlaceOf(hash, to));
    Walk(w, (t0_ms + 1300) * kMs, with(from + 0.5f * (to - from)));
    Walk(w, (t0_ms + 1700) * kMs, with(to));
    return Walk(w, (t0_ms + 1900) * kMs, with(to));
}

bool Said(const WorldSync::Out& out, const char* text) {
    for (const auto& n : out.notes) {
        if (n.find(text) != std::string::npos) return true;
    }
    return false;
}

// Row 175 (Forest Temple, Amy's blocks): several blocks push on one grid from
// ONE placed anchor. A block that comes to rest from the anchor's cell must
// not move it: that would shift the other blocks' grid in this game.
TEST_CASE("world: a shared grid anchor is never moved for one block's rest (row 175)") {
    const auto grid = Thing(0x900, 0, std::nullopt, "Obj_MovableBox_BasePosAnchor", {1.0f, 2.0f, 3.0f});
    const auto other = Thing(0x101, 0x51, std::nullopt, kBox, {7.0f, 2.0f, 3.0f});
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f}), other, grid});
    // Onto the anchor's cell: the anchor is 1.5 m from where the block rested.
    auto out = FollowPush(w, 1000, 0x100, 0x50, 2.5f, 1.0f, {other, grid});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].anchor == 0);
    // Off it again: the anchor is near the old rest but not the block's own.
    out = FollowPush(w, 5000, 0x100, 0x50, 1.0f, 4.0f, {other, grid});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].from[0] == doctest::Approx(1.0f));
    CHECK(out.blocks[0].anchor == 0);
    CHECK(Said(out, "shared grid base: left"));
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(7000 * kMs, poses);
    CHECK(poses.empty());
}

// A block's own anchor (placed with it) stays paired with it: it follows that
// block's next rest too, and is not moved for another block resting on it.
TEST_CASE("world: a block's own anchor follows it, and only it (row 175)") {
    const auto anchor = [](float x) {
        return Thing(0x900, 0, std::nullopt, "Obj_MovableBox_BasePosAnchor", {x, 2.0f, 3.0f});
    };
    const auto second = [](float x) { return Thing(0x101, 0x51, std::nullopt, kBox, {x, 2.0f, 3.0f}); };
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox), second(9.0f), anchor(1.0f)});
    auto out = FollowPush(w, 1000, 0x100, 0x50, 1.0f, 2.5f, {second(9.0f), anchor(1.0f)});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].anchor == 0x900);
    // Now 1.5 m from the block's first place, the anchor still is its own.
    out = FollowPush(w, 5000, 0x100, 0x50, 2.5f, 4.0f, {second(9.0f), anchor(2.5f)});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].anchor == 0x900);
    // The second block comes to rest from where that anchor lies: not its own.
    out = FollowPush(w, 9000, 0x101, 0x51, 9.0f, 4.0f, {Thing(0x100, 0x50, std::nullopt, kBox, {4.0f, 2.0f, 3.0f}), anchor(4.0f)});
    out = FollowPush(w, 13000, 0x101, 0x51, 4.0f, 5.5f, {Thing(0x100, 0x50, std::nullopt, kBox, {4.0f, 2.0f, 3.0f}), anchor(4.0f)});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].anchor == 0);
    CHECK(Said(out, "another block's or a shared grid base"));
}

// Row 175 review gap: a shared anchor placed exactly at one block's first place
// (Hyrule Castle: two Lon Lon boxes link to ONE Obj_MovableBox_BasePosAnchor,
// and the first box stands on it; romfs Banc, shared_anchors.py). It is no
// single block's own (kSharedAnchors), so that box's rest never moves it.
TEST_CASE("world: a shared anchor at one block's first place is never paired (Hyrule Castle boxes)") {
    const std::string scene = "HyruleCastle";
    const char* const box = "Obj_LonLonRanch_MovableBox_A_01";
    const proto::Vec3 on{31.6244f, 117.0387f, -146.6301f};  // the shared anchor, and box 1's first place
    const proto::Vec3 rest{33.1244f, 117.0387f, -146.6301f};  // 1.5 m east, where the other player left it
    const proto::Vec3 link{31.6244f, 117.0387f, -148.0f};
    const auto grid = Thing(0x900, 0, std::nullopt, "Obj_MovableBox_BasePosAnchor", on);
    const auto other = Thing(0x101, 0x51, std::nullopt, box, {31.6244f, 117.0387f, -145.1301f});
    const auto first = [&](proto::Vec3 at) { return Thing(0x100, 0x50, std::nullopt, box, at); };
    WorldSync w;
    Walk(w, 1000 * kMs, {first(on), other, grid}, link, 2, scene);
    proto::WorldMove m;
    m.player_number = 1;
    m.scene = scene;
    m.hash = 0x50;
    m.time_us = 2000 * kMs;
    m.position = {32.3744f, 117.0387f, -146.6301f};
    w.Receive(m);
    Walk(w, 2100 * kMs, {first(on), other, grid}, link, 2, scene);
    proto::WorldPlace p;
    p.player_number = 1;
    p.scene = scene;
    p.hash = 0x50;
    p.position = rest;
    w.Receive(p);
    Walk(w, 2300 * kMs, {first(m.position), other, grid}, link, 2, scene);
    Walk(w, 2700 * kMs, {first(rest), other, grid}, link, 2, scene);
    const auto out = Walk(w, 2900 * kMs, {first(rest), other, grid}, link, 2, scene);
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].anchor == 0);
    CHECK(Said(out, "shared grid base: left"));
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(3000 * kMs, poses);
    CHECK(poses.empty());
}

// deku-visuals-b (0.10.1 playtest): the second player's push of a block the
// first had moved jumped to a place between the two; that jump (our game's
// push from the stale start) is told. It is still our push and is sent.
TEST_CASE("world: a push from the old rest after a followed push is told") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.0f));
    w.Receive(MoveOf(0x50, 2100 * kMs, 2.0f));
    Walk(w, 2100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(PlaceOf(0x50, 3.0f));
    Walk(w, 2300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.0f, 2.0f, 3.0f})});
    Walk(w, 2700 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})});
    auto out = Walk(w, 2900 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})});
    REQUIRE(out.blocks.size() == 1);
    CHECK_FALSE(out.blocks[0].snap);
    Walk(w, 5000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})}, proto::Vec3{3.0f, 2.0f, 4.0f});
    // Our player pushes; the game starts the push from 1.0 (the stale start).
    out = Walk(w, 5100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}, proto::Vec3{1.4f, 2.0f, 4.0f});
    CHECK(Sent<proto::WorldMove>(out).size() == 1);
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].snap);
    CHECK(out.blocks[0].from[0] == doctest::Approx(1.0f));
    CHECK(out.blocks[0].to[0] == doctest::Approx(3.0f));
    bool said = false;
    for (const auto& n : out.notes) said |= n.find("jumped back toward its old rest") != std::string::npos;
    CHECK(said);
    // Told once.
    out = Walk(w, 5200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.6f, 2.0f, 3.0f})}, proto::Vec3{1.6f, 2.0f, 4.0f});
    CHECK(out.blocks.empty());
}

TEST_CASE("world: a plain push after a followed push is no snap") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 2.0f));
    Walk(w, 2100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(PlaceOf(0x50, 3.0f));
    Walk(w, 2300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})});
    Walk(w, 2900 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})});
    Walk(w, 5000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {3.0f, 2.0f, 3.0f})}, proto::Vec3{3.0f, 2.0f, 4.0f});
    // Back toward the old place, but a step at a time: a real push.
    auto out = Walk(w, 5100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.9f, 2.0f, 3.0f})}, proto::Vec3{2.9f, 2.0f, 4.0f});
    CHECK(out.blocks.empty());
    CHECK(Sent<proto::WorldMove>(out).size() == 1);
}

TEST_CASE("world: a block first seen after it was moved is fixed from where it was made (issue 147)") {
    WorldSync w;
    Walk(w, 1000 * kMs, {});
    w.Receive(PlaceOf(0x50, 7.0f));  // the server's replay as we entered
    Walk(w, 30000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    Walk(w, 30200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {7.0f, 2.0f, 3.0f})});
    const auto out = Walk(w, 30600 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {7.0f, 2.0f, 3.0f})});
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].from[0] == doctest::Approx(1.0f));
    CHECK(out.blocks[0].to[0] == doctest::Approx(7.0f));
    CHECK(out.blocks[0].anchor == 0);  // none seen
}

TEST_CASE("world: a pot carried by another player asks for no block fix") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x51, 1, "Obj_Pot_A_01")});
    w.Receive(MoveOf(0x51, 2000 * kMs, 1.0f));
    w.Receive(PlaceOf(0x51, 4.0f));
    Walk(w, 2100 * kMs, {Thing(0x100, 0x51, 1, "Obj_Pot_A_01", {3.0f, 2.0f, 3.0f})});
    const auto out = Walk(w, 3000 * kMs, {Thing(0x100, 0x51, 1, "Obj_Pot_A_01", {4.0f, 2.0f, 3.0f})});
    CHECK(out.blocks.empty());
}

namespace {

void PutFloats(FakeGame& g, std::uint64_t at, std::initializer_list<float> v, std::size_t stride = 4) {
    std::size_t i = 0;
    for (const float f : v) {
        g.Put(at + stride * i++, &f, 4);
    }
}

float FloatAt(const FakeGame& g, std::uint64_t at) {
    std::uint8_t b[4];
    for (int i = 0; i < 4; ++i) {
        b[i] = g.bytes.at(at + i);
    }
    float f = 0.0f;
    std::memcpy(&f, b, 4);
    return f;
}

// A block's memory: the actor, its component table, one component and the
// physics root, all zero.
constexpr std::uint64_t kBlockActor = 0x2100100000, kBlockTable = 0x2100200000,
                        kBlockComp = 0x2100300000, kBlockPhysics = 0x2100400000,
                        kBlockRoot = 0x2100500000;
void BlockMemory(FakeGame& g) {
    for (std::uint64_t a = 0; a < 0x600; a += 8) g.Word(kBlockActor + a, 0);
    for (std::uint64_t a = 0; a < 0x300; a += 8) g.Word(kBlockTable + a, 0);
    for (std::uint64_t a = 0; a < 0x200; a += 8) g.Word(kBlockComp + a, 0);
    for (std::uint64_t a = 0; a < 0x200; a += 8) g.Word(kBlockPhysics + a, 0);
    for (std::uint64_t a = 0; a < 0x400; a += 8) g.Word(kBlockRoot + a, 0);
    g.Word(kBlockActor + 0x270, kBlockTable);
    g.Word(kBlockTable + 0x10, kBlockComp);
    g.Word(kBlockTable + 0x50, kBlockPhysics);
    g.Word(kBlockPhysics + 0x20, kBlockRoot);
}

} // namespace

TEST_CASE("world: only push blocks get a rest fix, not an Armos statue (issue 147 review)") {
    CHECK(CoopWorld::IsPushBlock(kBox));
    CHECK(CoopWorld::IsPushBlock("Obj_MovableBox_A_01"));
    CHECK(CoopWorld::IsPushBlock("Obj_SliderBox_A_01"));
    CHECK_FALSE(CoopWorld::IsPushBlock("Obj_AmosStatue_A_01"));
    CHECK_FALSE(CoopWorld::IsPushBlock("Obj_Goron_Statue_A_01"));  // its moves shared, no rest fix (like Armos)
    CHECK_FALSE(CoopWorld::IsPushBlock("Obj_MovableBox_BasePosAnchor"));
    for (const char* name : {"Obj_AmosStatue_A_01", "Obj_SliderBox_A_01"}) {
        CAPTURE(name);
        WorldSync w;
        Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, name)});
        w.Receive(PlaceOf(0x50, 4.0f));
        Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, name, {4.0f, 2.0f, 3.0f})});
        const auto out = Walk(w, 1700 * kMs, {Thing(0x100, 0x50, std::nullopt, name, {4.0f, 2.0f, 3.0f})});
        CHECK(out.blocks.size() == (std::string_view(name).starts_with("Obj_SliderBox_") ? 1u : 0u));
    }
}

TEST_CASE("world: a token far from where its Skulltula was seen is its own when the Skulltula just died (items-sync)") {
    const auto dying = [](proto::Vec3 at = kGoldAt) { return Thing(0x100, kGoldHash, 0, kGold, at); };
    WorldSync a;
    GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(a, 1050 * kMs, {dying()});
    // Knocked 6 m away as it died: the token is not within 3 m of where we saw it.
    GraveWalk(a, 1100 * kMs, {});
    const proto::Vec3 by_token{7.0f, 2.0f, 4.0f};  // our Link walked over to it
    Walk(a, 1200 * kMs, {Token(0x200, {7.0f, 2.5f, 3.0f})}, by_token, 2, kGrave);
    std::vector<proto::WorldBreak> sent;
    for (std::uint64_t t = 1300; t <= 2800; t += 100) {
        for (const auto& b : Sent<proto::WorldBreak>(Walk(a, t * kMs, {}, by_token, 2, kGrave))) {
            sent.push_back(b);
        }
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == CoopWorld::TokenId(kGoldHash));

    // Taken elsewhere: B's far token goes too.
    WorldSync b;
    GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(b, 1050 * kMs, {dying()});
    GraveWalk(b, 1100 * kMs, {});
    GraveWalk(b, 1200 * kMs, {Token(0x300, {1.0f, -6.0f, 3.0f})});  // fell 9 m
    b.Receive(BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave));
    GraveWalk(b, 1300 * kMs, {Token(0x300, {1.0f, -6.0f, 3.0f})});
    CHECK(Removed(b, 0x300));

    // Not its: long after it left, farther than 12 m, or it left alive (its room unloaded).
    WorldSync c;
    GraveWalk(c, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(c, 1050 * kMs, {dying()});
    GraveWalk(c, 1100 * kMs, {});
    GraveWalk(c, 7000 * kMs, {Token(0x400, {7.0f, 2.5f, 3.0f})});
    WorldSync d;
    GraveWalk(d, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(d, 1050 * kMs, {dying()});
    GraveWalk(d, 1100 * kMs, {});
    GraveWalk(d, 1200 * kMs, {Token(0x500, {20.0f, 2.5f, 3.0f})});
    WorldSync e;
    GraveWalk(e, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(e, 1100 * kMs, {});
    const proto::Vec3 by_e{7.0f, 2.0f, 4.0f};
    Walk(e, 1200 * kMs, {Token(0x600, {7.0f, 2.5f, 3.0f})}, by_e, 2, kGrave);
    for (std::uint64_t t = 7100; t <= 8600; t += 100) {
        CHECK(Sent<proto::WorldBreak>(GraveWalk(c, t * kMs, {})).empty());
    }
    for (std::uint64_t t = 1300; t <= 2800; t += 100) {
        CHECK(Sent<proto::WorldBreak>(GraveWalk(d, t * kMs, {})).empty());
        CHECK(Sent<proto::WorldBreak>(Walk(e, t * kMs, {}, by_e, 2, kGrave)).empty());
    }
}

TEST_CASE("world: two tokens after one Skulltula died: only one takes its id (items-sync review)") {
    // A second token (from a Skulltula with no placement) near the first:
    // it must not get the known token's id, or its taking deletes the other
    // game's real token.
    const proto::Vec3 by{7.0f, 2.0f, 4.0f};
    WorldSync a;
    GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(a, 1050 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt)});
    GraveWalk(a, 1100 * kMs, {});
    Walk(a, 1200 * kMs, {Token(0x200, {7.0f, 2.5f, 3.0f}), Token(0x300, {7.5f, 2.5f, 9.0f})}, by, 2, kGrave);
    // The first (at 7, 3) stays; the second (6 m off) is taken by our Link.
    const proto::Vec3 far_link{7.5f, 2.0f, 9.0f};
    std::vector<proto::WorldBreak> sent;
    Walk(a, 1300 * kMs, {Token(0x200, {7.0f, 2.5f, 3.0f})}, far_link, 2, kGrave);
    for (std::uint64_t t = 1400; t <= 2900; t += 100) {
        for (const auto& b : Sent<proto::WorldBreak>(
                 Walk(a, t * kMs, {Token(0x200, {7.0f, 2.5f, 3.0f})}, far_link, 2, kGrave))) {
            sent.push_back(b);
        }
    }
    CHECK(sent.empty());  // the second token has no id: nothing goes out for it

    // Two Skulltulas died in the window: the token is the one that left last.
    constexpr std::uint64_t kOther = 0x1234567890abcdefULL;
    const proto::Vec3 other_at{9.0f, 3.0f, 3.0f};
    WorldSync b;
    GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt), Thing(0x110, kOther, 1, kGold, other_at)});
    GraveWalk(b, 1050 * kMs, {Thing(0x100, kGoldHash, 0, kGold, kGoldAt), Thing(0x110, kOther, 1, kGold, other_at)});
    GraveWalk(b, 1100 * kMs, {Thing(0x110, kOther, 0, kGold, other_at)});  // X left first, the other last
    GraveWalk(b, 1200 * kMs, {});
    const proto::Vec3 mid{5.0f, -4.0f, 3.0f};  // over 3 m from both
    Walk(b, 1300 * kMs, {Token(0x200, mid)}, mid, 2, kGrave);
    sent.clear();
    for (std::uint64_t t = 1400; t <= 2900; t += 100) {
        for (const auto& br : Sent<proto::WorldBreak>(Walk(b, t * kMs, {}, mid, 2, kGrave))) {
            sent.push_back(br);
        }
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == CoopWorld::TokenId(kOther));
}

namespace {

// The block's push node (ExecuteMovableBoxControl), as the game lays it out:
// its vtable, owner chain [[[node+8]+8]+0x1f0] = actor, reached from a
// component through one more object.
constexpr std::uint64_t kNodeMain = 0x0080004000, kNodeHolder = 0x2100600000, kNode = 0x2100700000,
                        kNodeCtx = 0x2100800000, kNodeAi = 0x2100900000;
void BlockNodeMemory(FakeGame& g) {
    BlockMemory(g);
    for (std::uint64_t a = 0; a < 0x200; a += 8) g.Word(kNodeHolder + a, 0);
    for (std::uint64_t a = 0; a < 0x200; a += 8) g.Word(kNode + a, 0);
    for (std::uint64_t a = 0; a < 0x200; a += 8) g.Word(kNodeAi + a, 0);
    g.Word(kBlockComp + 0x38, kNodeHolder);  // component -> holder -> node
    g.Word(kNodeHolder + 0x10, kNode);
    g.Word(kNode, kNodeMain + CoopWorld::BlockNode::kVtable);
    g.Word(kNode + 8, kNodeCtx);
    g.Word(kNodeCtx + 8, kNodeAi);
    g.Word(kNodeAi + 0x1f0, kBlockActor);
}

} // namespace

TEST_CASE("world: the block's push node is the one its start named, checked by vtable and owner (issue 147)") {
    FakeGame g;
    BlockNodeMemory(g);
    CoopWorld::NodeStarts starts;
    // Never started (no patch 0029, or not entered yet): none, and no heap search.
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts));
    starts.Push(kNode, kBlockActor);
    const auto node = CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts);
    REQUIRE(node);
    CHECK(*node == kNode);
    // Another actor's start does not name this block's node.
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor + 0x1000, kNodeMain, starts));
    // The node now another block's (owner is not this actor): not taken.
    g.Word(kNodeAi + 0x1f0, kBlockActor + 0x1000);
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts));
    g.Word(kNodeAi + 0x1f0, kBlockActor);
    // Freed and reused (another vtable): not taken.
    g.Word(kNode, kNodeMain + 0x1234);
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts));
    // The two node classes built on ExecuteMovableBoxControl, whose Enter runs the same start: taken.
    for (const std::uint64_t vtable : CoopWorld::BlockNode::kVtables) {
        g.Word(kNode, kNodeMain + vtable);
        CHECK(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts) == std::optional<std::uint64_t>(kNode));
    }
    // Another main: not taken.
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain + 0x1000, starts));
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, 0, starts));
}

TEST_CASE("world: node starts keep each actor's newest node, a torn or stale pair fails the owner check") {
    FakeGame g;
    BlockNodeMemory(g);
    CoopWorld::NodeStarts starts;
    starts.Push(0, kBlockActor);  // (nothing kept without a node or an actor)
    starts.Push(kNode, 0);
    CHECK(starts.Count() == 0);
    // An older node of this actor (since freed: its owner chain is gone) before the live one.
    constexpr std::uint64_t kOldNode = 0x2100a00000;
    for (std::uint64_t a = 0; a < 0x40; a += 8) g.Word(kOldNode + a, 0);
    g.Word(kOldNode, kNodeMain + CoopWorld::BlockNode::kVtable);
    starts.Push(kOldNode, kBlockActor);
    starts.Push(kNode, kBlockActor);
    starts.Push(kNode, kBlockActor);  // entered again: listed once
    CHECK((starts.NewestFor(kBlockActor) == std::vector<std::uint64_t>{kNode, kOldNode}));
    CHECK(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, starts) == std::optional<std::uint64_t>(kNode));
    // A pair naming this actor with another actor's node (torn): its owner chain says no.
    CoopWorld::NodeStarts torn;
    torn.Push(kOldNode, kBlockActor);
    CHECK_FALSE(CoopWorld::FindBlockNode(g.Reader(), kBlockActor, kNodeMain, torn));
    // The ring keeps the newest kSlots starts: one pushed out is not found any more.
    for (std::size_t i = 0; i < CoopWorld::NodeStarts::kSlots; ++i) {
        starts.Push(0x2200000000 + 0x1000 * i, 0x2300000000 + 0x1000 * i);
    }
    CHECK(starts.NewestFor(kBlockActor).empty());
    starts.Push(kNode, kBlockActor);
    CHECK((starts.NewestFor(kBlockActor) == std::vector<std::uint64_t>{kNode}));
    starts.Clear();
    CHECK(starts.NewestFor(kBlockActor).empty());
}

TEST_CASE("world: a followed push puts the new rest in the push node's target and start (issue 147)") {
    FakeGame g;
    BlockNodeMemory(g);
    const proto::Vec3 from{-51.06f, 79.27f, 47.1f}, to{-51.06f, 79.27f, 45.6f};
    PutFloats(g, kNode + CoopWorld::BlockNode::kBase, {-51.06f, 79.27f, 47.1f});  // grid base
    PutFloats(g, kNode + CoopWorld::BlockNode::kGoal, {-51.06f, 79.27f, 42.6f});  // the answer
    PutFloats(g, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 47.1f});
    PutFloats(g, kNode + CoopWorld::BlockNode::kStart, {-51.07f, 79.27f, 47.11f});
    const auto words = CoopWorld::NodeRestWords(g.Reader(), kNode, from, to);
    REQUIRE(words.where.size() == 2);
    CHECK(words.where[0] == "node+0xfc");
    CHECK(words.where[1] == "node+0x108");
    REQUIRE(words.writes.size() == 6);
    for (const auto& w : words.writes) {
        g.Put(w.address, &w.value, 4);
    }
    CHECK(FloatAt(g, kNode + 0xfc + 8) == 45.6f);
    CHECK(FloatAt(g, kNode + 0x108) == -51.06f);
    CHECK(FloatAt(g, kNode + 0x108 + 8) == 45.6f);
    CHECK(FloatAt(g, kNode + 0x40 + 8) == 47.1f);  // base left alone
    CHECK(FloatAt(g, kNode + 0x4c + 8) == 42.6f);  // goal left alone
    // Mid-push here: the start is the old place, the target the next cell.
    {
        FakeGame m;
        BlockNodeMemory(m);
        PutFloats(m, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 45.6f});
        PutFloats(m, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 47.1f});
        const auto busy = CoopWorld::NodeRestWords(m.Reader(), kNode, from, to);
        CHECK(busy.busy);
        CHECK(busy.writes.empty());
    }
    // Already at the new place, or a move under 5 cm: nothing.
    CHECK(CoopWorld::NodeRestWords(g.Reader(), kNode, from, to).writes.empty());
    CHECK(CoopWorld::NodeRestWords(g.Reader(), kNode, to, {-51.06f, 79.27f, 45.62f}).writes.empty());
}

TEST_CASE("world: a cleared puzzle's block pulled off its answer does not start again (row 244)") {
    // hs-block-grip diag 2 (2026-11-23): the Deku basement block loads on its answer (z 42.60) in both games, its
    // room cleared (ForceOnState on). A pulled it to 44.85; B ran the node's start again there, took the start's
    // room-load end and put its block back on the answer ("jumped back toward its old rest").
    const proto::Vec3 goal{-51.06f, 79.27f, 42.6f};
    const proto::Vec3 off{-51.06f, 79.27f, 44.85f};
    CHECK_FALSE(CoopWorld::NodeMayStartAgain(true, goal, off));
    CHECK_FALSE(CoopWorld::NodeMayStartAgain(true, goal, {-51.06f, 79.27f, 44.1f}));  // a whole cell off too
    // On its answer (across; its height aside), the answer end agrees.
    CHECK(CoopWorld::NodeMayStartAgain(true, goal, {-51.06f, 79.27f, 42.6f}));
    CHECK(CoopWorld::NodeMayStartAgain(true, goal, {-51.0f, 82.0f, 42.65f}));
    // Not cleared, or no goal: the start's grid end, as before (its places are put at the rest after it).
    CHECK(CoopWorld::NodeMayStartAgain(false, goal, off));
    CHECK(CoopWorld::NodeMayStartAgain(true, {NAN, NAN, NAN}, off));
}

TEST_CASE("world: a node start that aims at a grid cell is put back to the block's rest (row 244)") {
    // hs-block-grip (2026-11-22): A let the Deku basement block go mid-pull at z 44.85, between the cells 44.1 and
    // 45.6 of its base 47.1. B's node start set the target to the cell 44.1 and B's block slid there by itself
    // ("jumped back toward its old rest"), as in piscesgamer97's Dodongo's Cavern block room.
    FakeGame g;
    BlockNodeMemory(g);
    const proto::Vec3 to{-51.06f, 79.27f, 44.85f};
    PutFloats(g, kNode + CoopWorld::BlockNode::kBase, {-51.06f, 79.27f, 47.1f});
    PutFloats(g, kNode + CoopWorld::BlockNode::kGoal, {-51.06f, 79.27f, 42.6f});
    PutFloats(g, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 44.1f});  // the start's grid cell
    PutFloats(g, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 44.85f});  // the place
    const auto at = CoopWorld::NodeTargetAtRest(g.Reader(), kNode, to);
    REQUIRE(at.where.size() == 1);
    CHECK(at.where[0] == "node+0xfc");
    REQUIRE(at.writes.size() == 3);
    for (const auto& w : at.writes) {
        g.Put(w.address, &w.value, 4);
    }
    CHECK(FloatAt(g, kNode + 0xfc + 8) == 44.85f);
    CHECK(FloatAt(g, kNode + 0xfc) == -51.06f);
    CHECK(FloatAt(g, kNode + 0x108 + 8) == 44.85f);
    CHECK(FloatAt(g, kNode + 0x40 + 8) == 47.1f);  // base left alone
    CHECK(FloatAt(g, kNode + 0x4c + 8) == 42.6f);  // goal left alone
    // Now idle at the rest: nothing more; a rest on a cell (the start aimed at the place) needs nothing either.
    CHECK(CoopWorld::NodeTargetAtRest(g.Reader(), kNode, to).writes.empty());
    CHECK(CoopWorld::NodeTargetAtRest(g.Reader(), kNode, {-51.06f, 79.27f, 44.86f}).writes.empty());  // within 2 cm
    // Both places off (a start that read another place): both put right, target first.
    {
        FakeGame m;
        BlockNodeMemory(m);
        PutFloats(m, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 45.6f});
        PutFloats(m, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 45.6f});
        const auto both = CoopWorld::NodeTargetAtRest(m.Reader(), kNode, to);
        REQUIRE(both.where.size() == 2);
        CHECK(both.where[0] == "node+0xfc");
        CHECK(both.where[1] == "node+0x108");
        CHECK(both.writes.size() == 6);
    }
    // A NaN word (unset) is put right; an unreadable node or a rest that is not a place is left alone.
    {
        FakeGame m;
        BlockNodeMemory(m);
        PutFloats(m, kNode + CoopWorld::BlockNode::kTarget, {NAN, NAN, NAN});
        PutFloats(m, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 44.85f});
        CHECK(CoopWorld::NodeTargetAtRest(m.Reader(), kNode, to).writes.size() == 3);
        CHECK(CoopWorld::NodeTargetAtRest(m.Reader(), kNode, {NAN, 0.0f, 0.0f}).writes.empty());
        CHECK(CoopWorld::NodeTargetAtRest(m.Reader(), 0x7700000000, to).writes.empty());
    }
}

// ------------------------------- the Deku Tree basement's moving floor (issue 196)

TEST_CASE("world: the Deku Tree's moving floor is left to its own wave: never sent, never written (issue 196)") {
    // fable-g3-objects: the floor is in one placement group with its GroundControlActor_WaveLoop (4 m, 18 s),
    // which moves it in every game. Sending its place and holding it elsewhere gave it two masters.
    const char* floor = "Obj_Deku_MoveFloor_A_01";
    CHECK_FALSE(CoopWorld::IsWorldObject(floor));
    CHECK_FALSE(CoopWorld::IsWorldObject("Obj_Deku_MoveFloor_A_02"));
    CHECK_FALSE(CoopWorld::IsMovable(floor));
    CHECK_FALSE(CoopWorld::IsShifter(floor));
    const proto::Vec3 link{1.0f, 2.0f, 5.0f};  // next to it
    auto at = [&](float x) { return Thing(0x400, 0x71, std::nullopt, floor, {x, 2.0f, 3.0f}); };

    // A: the floor waves 4 m with our Link beside it: nothing is sent.
    WorldSync a;
    Walk(a, 1000 * kMs, {at(1.0f)}, link);
    std::uint64_t t = 1100;
    for (int i = 1; i <= 40; ++i, t += 100) {
        const float x = 1.0f + 4.0f * static_cast<float>(i % 20) / 20.0f;
        CHECK(Walk(a, t * kMs, {at(x)}, link).send.empty());
    }
    // B: a place for that floor from an older build's game is not put on ours.
    WorldSync b;
    Walk(b, 1000 * kMs, {at(1.0f)}, link);
    b.Receive(PlaceOf(0x71, 5.0f));
    for (std::uint64_t u = 1100; u <= 5000; u += 500) {
        CHECK(Walk(b, u * kMs, {at(1.0f)}, link).send.empty());
        std::vector<CoopObjects::PoseWrite> poses;
        b.Poses(u * kMs, poses);
        CHECK(poses.empty());
    }
}

TEST_CASE("world: a placement queued just before the session ended is dropped with it") {
    // Another player's key write is queued for the next Tick
    // (QueueTakenPlacement). If the session ends first, Reset drops it: applied
    // in the next session, it would take a Skulltula that save never took.
    WorldSync w;
    CoopWorld::QueueTakenPlacement(kGoldHash);
    w.Reset();
    GraveWalk(w, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(w, 1100 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    CHECK_FALSE(w.IsSkulltulaTaken(kGoldHash));
    CHECK_FALSE(Removed(w, 0x100));
}

// ------------------------------------------------- row 98(2): trigger guards (Trigger::follow)

TEST_CASE("world: a trigger keeper waits for another game's moves, rest place and break, then lands") {
    // A block whose push onto a press switch would make our own asker ask that player's event here: while it is a
    // keeper (our game has not played the event) its moves and rest place are not followed.
    WorldSync w;
    w.SetTriggerKeepers({0x50});
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.0f));
    w.Receive(MoveOf(0x50, 2100 * kMs, 2.0f));
    w.Receive(PlaceOf(0x50, 2.5f));
    const auto kept = Walk(w, 2200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    CHECK(kept.send.empty());
    CHECK(std::any_of(kept.notes.begin(), kept.notes.end(),
                      [](const std::string& n) { return n.find("waits (move)") != std::string::npos; }));
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2300 * kMs, poses);
    CHECK(poses.empty());
    Walk(w, 3000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Poses(3100 * kMs, poses);
    CHECK(poses.empty());
    // Our game played the event: no keeper any more; their rest place lands.
    w.SetTriggerKeepers({});
    Walk(w, 4000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Poses(4100 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].address == 0x100);
    CHECK(poses[0].position[0] == doctest::Approx(2.5f));

    // Our own push of a keeper is our own play: sent as usual.
    WorldSync v;
    v.SetTriggerKeepers({0x50});
    Walk(v, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    const auto push = Walk(v, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.5f, 2.0f, 3.0f})});
    CHECK(Sent<proto::WorldMove>(push).size() == 1);

    // A hammer switch's (a faller's) press by another game waits too, then is made.
    WorldSync b;
    b.SetTriggerKeepers({0x11});
    Walk(b, 1000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    Walk(b, 5000 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    b.Receive(BreakOf(0x11));
    for (std::uint64_t t = 5100; t < 8000; t += 100) {
        CHECK(Walk(b, t * kMs, {Thing(0x100, 0x11, 1, kPillar)}).lives.empty());
    }
    CHECK(b.Removes().empty());
    b.SetTriggerKeepers({});
    const auto felled = Walk(b, 8100 * kMs, {Thing(0x100, 0x11, 1, kPillar)});
    REQUIRE(felled.lives.size() == 1);
    CHECK(felled.lives[0].life == 0);
}

// fix-deku-blocks-0152 (handout 3.1): a block tied to a puzzle jingle (the Deku Tree's block onto its web room's step
// switch) did not move for the other player: the keeper held all of another game's moves until our game played the
// event. Now a keeper with a step switch follows the moves away from it; only the stretch onto the switch waits.
TEST_CASE("world: a trigger keeper with a step switch follows another game's moves away from it") {
    WorldSync w;
    w.SetTriggerKeepers({0x50});
    w.SetTriggerSpots({{0x50, {20.0f, 2.0f, 3.0f}}});
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    w.Receive(MoveOf(0x50, 2000 * kMs, 2.0f));
    w.Receive(MoveOf(0x50, 2100 * kMs, 3.0f));
    const auto far = Walk(w, 2200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    CHECK(std::any_of(far.notes.begin(), far.notes.end(),
                      [](const std::string& n) { return n.find("moved by another player") != std::string::npos; }));
    std::vector<CoopObjects::PoseWrite> poses;
    w.Poses(2300 * kMs, poses);
    CHECK(!poses.empty());
    const auto at = [](float x) { return Thing(0x100, 0x50, std::nullopt, kBox, {x, 2.0f, 3.0f}); };
    // The mover rests at 5 (a grid place), then pushes on.
    w.Receive(PlaceOf(0x50, 5.0f));
    Walk(w, 2300 * kMs, {at(3.0f)});
    w.Receive(MoveOf(0x50, 2900 * kMs, 17.0f));
    Walk(w, 3000 * kMs, {at(17.0f)});
    // The stretch onto the switch: not followed, nor its rest place on it, until our game played the event. Our copy
    // is in the middle of the push (17): it goes back to the mover's last rest place (5), no fix or anchor at 17.
    w.Receive(MoveOf(0x50, 3100 * kMs, 18.5f));
    const auto near = Walk(w, 3200 * kMs, {at(17.0f)});
    CHECK(near.blocks.empty());
    poses.clear();
    w.Poses(3250 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(5.0f));
    CHECK(std::any_of(near.notes.begin(), near.notes.end(), [](const std::string& n) {
        return n.find("waits (move onto its switch)") != std::string::npos;
    }));
    w.Receive(PlaceOf(0x50, 20.0f));
    const auto back = Walk(w, 3800 * kMs, {at(5.0f)});
    REQUIRE(back.blocks.size() == 1);
    CHECK(back.blocks[0].to[0] == doctest::Approx(5.0f));
    Walk(w, 6000 * kMs, {at(5.0f)});
    poses.clear();
    w.Poses(6100 * kMs, poses);
    CHECK(poses.empty());
    w.SetTriggerKeepers({});
    Walk(w, 7000 * kMs, {at(5.0f)});
    w.Poses(7100 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(20.0f));
}

// Row 166 (0.11.6 Dodongo playtest): a block whose room loaded after another player pushed it is first seen where
// the map put it, then put at the shared rest; our player never touched it, so its fix is untouched.
TEST_CASE("world: row 166: a block first seen after another's push gives an untouched fix") {
    WorldSync w;
    Walk(w, 1000 * kMs, {});  // in the scene, the block's room not loaded yet
    w.Receive(PlaceOf(0x50, 2.5f));  // the server's rest place, from another player's push
    Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});  // the room loads: seen at the map's place
    Walk(w, 1300 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f})});
    WorldSync::Out out;
    for (std::uint64_t t = 1500; t <= 4000 && out.blocks.empty(); t += 200) {
        out = Walk(w, t * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f})});
    }
    REQUIRE(out.blocks.size() == 1);
    CHECK(out.blocks[0].untouched);
    CHECK(out.blocks[0].to[0] == doctest::Approx(2.5f));
}

TEST_CASE("world: row 166: a followed push our own push gave way to is not untouched") {
    // We are player 2 and pushing; player 1's moves come in: ours stop (contested), theirs are placed.
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)});
    Walk(w, 1100 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})});
    w.Receive(MoveOf(0x50, 1150 * kMs, 1.6f, 1));
    w.Receive(MoveOf(0x50, 1200 * kMs, 2.0f, 1));
    Walk(w, 1200 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})});
    REQUIRE(w.MoverOf(0x50) == 1);
    w.Receive(PlaceOf(0x50, 2.5f));
    WorldSync::Out out;
    for (std::uint64_t t = 1400; t <= 4000 && out.blocks.empty(); t += 200) {
        out = Walk(w, t * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {2.5f, 2.0f, 3.0f})});
    }
    REQUIRE(out.blocks.size() == 1);
    CHECK_FALSE(out.blocks[0].untouched);
}

TEST_CASE("world: row 166: an untouched block's node runs its start again unless it starts from the new rest") {
    const proto::Vec3 from{-51.06f, 79.27f, 47.3f}, to{-51.06f, 79.27f, 45.6f};
    // Its room loaded late: the node started at the map's place (+0x108), its target the grid cell (+0xfc). The
    // strict check calls that mid-push; untouched, the start runs.
    FakeGame g;
    BlockNodeMemory(g);
    PutFloats(g, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 47.1f});
    PutFloats(g, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 47.3f});
    CHECK(CoopWorld::NodeRestWords(g.Reader(), kNode, from, to).busy);
    const auto words = CoopWorld::NodeRestWords(g.Reader(), kNode, from, to, true);
    CHECK_FALSE(words.busy);
    CHECK(words.writes.size() == 6);
    // Neither place at `from` (it settled on its way in): still stale, untouched.
    FakeGame n;
    BlockNodeMemory(n);
    PutFloats(n, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.0f, 47.1f});
    PutFloats(n, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.6f, 47.3f});
    CHECK(CoopWorld::NodeRestWords(n.Reader(), kNode, from, to).writes.empty());
    CHECK(CoopWorld::NodeRestWords(n.Reader(), kNode, from, to, true).writes.size() == 6);
    // Already starts from the new rest: left alone.
    FakeGame d;
    BlockNodeMemory(d);
    PutFloats(d, kNode + CoopWorld::BlockNode::kTarget, {-51.06f, 79.27f, 45.6f});
    PutFloats(d, kNode + CoopWorld::BlockNode::kStart, {-51.06f, 79.27f, 45.6f});
    CHECK(CoopWorld::NodeRestWords(d.Reader(), kNode, from, to, true).writes.empty());
}

TEST_CASE("world: our Link at a block another player still moves is said once every 10 s (push diagnostics)") {
    WorldSync w;
    const proto::Vec3 at_it{1.5f, 2.0f, 3.0f};
    Walk(w, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, at_it);
    w.Receive(MoveOf(0x50, 2000 * kMs, 1.2f));
    auto out = Walk(w, 2050 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})}, at_it);
    CHECK(Said(out, "our Link is at it while it follows another player's move (theirs is live)"));
    w.Receive(MoveOf(0x50, 2100 * kMs, 1.4f));
    out = Walk(w, 2150 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.4f, 2.0f, 3.0f})}, at_it);
    CHECK_FALSE(Said(out, "our Link is at it"));  // once every 10 s
    // Far from it: never said.
    WorldSync far;
    Walk(far, 1000 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox)}, proto::Vec3{20.0f, 2.0f, 3.0f});
    far.Receive(MoveOf(0x50, 2000 * kMs, 1.2f));
    CHECK_FALSE(Said(Walk(far, 2050 * kMs, {Thing(0x100, 0x50, std::nullopt, kBox, {1.2f, 2.0f, 3.0f})},
                          proto::Vec3{20.0f, 2.0f, 3.0f}),
                     "our Link is at it"));
}

// ------------------------------------- Gold Skulltulas Shared: the owed token (row 63)

namespace {
bool Has(const std::vector<std::uint64_t>& list, std::uint64_t v) {
    return std::find(list.begin(), list.end(), v) != list.end();
}
// B saw its copy of the Skulltula, then the copy went with no death of its own (asleep, far, or deleted
// after the objects sync's grace): A's kill owes B the token.
void CopyGoesWithNoDeath(WorldSync& b) {
    GraveWalk(b, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(b, 1100 * kMs, {});
    b.OweToken(kGoldHash, kGoldAt, 1100 * kMs);
}
} // namespace

TEST_CASE("world: a seed with shuffled Skulltulas gets no vanilla token made here (audit-rando-coop-locations-0152)") {
    CoopGoldMode::ResetForTest();
    struct Seed {
        Seed() { CoopShopSale::SetSeedTokensElsewhere(true); }
        ~Seed() { CoopShopSale::SetSeedTokensElsewhere(false); }
    } seed;
    WorldSync b;
    CopyGoesWithNoDeath(b);
    for (std::uint64_t t = 1200; t < 1500 + WorldSync::kTokenOwedUs / 1000; t += 100) {
        GraveWalk(b, t * kMs, {});
        CHECK(b.MadeTokens().empty());
    }
}

namespace {
struct TokensMoved {  // a seed that places tokens off the Skulltulas
    TokensMoved() { CoopShopSale::SetSeedTokensElsewhere(true); }
    ~TokensMoved() { CoopShopSale::SetSeedTokensElsewhere(false); }
};
proto::DropSpawn Named(const char* actor, std::uint64_t placement = kGoldHash) {
    proto::DropSpawn d;
    d.player_number = 1;
    d.id = {proto::ObjectKind::made, 1, placement};
    d.scene = kGrave;
    d.actor = actor;
    d.position = kGoldAt;
    d.flags = proto::drop_spawn::sourced;
    d.source = {proto::ObjectKind::placed, 0, placement};
    return d;
}
} // namespace

TEST_CASE("world: a seed's item at a Gold Skulltula is named to the other games (fix-rando-owed-token-item-0152)") {
    CoopGoldMode::ResetForTest();
    const Seen item = Thing(0x200, 0, std::nullopt, "Obj_Hookshot_GS", kGoldAt);
    const auto named = [&](WorldSync& a, std::uint64_t t) { return Sent<proto::DropSpawn>(GraveWalk(a, t * kMs, {item})); };
    {
        TokensMoved seed;
        WorldSync a;
        GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
        const auto first = named(a, 1100);
        REQUIRE(first.size() == 1);
        CHECK(first[0].actor == "Obj_Hookshot_GS");
        CHECK(first[0].source == proto::ObjectId{proto::ObjectKind::placed, 0, kGoldHash});
        CHECK(first[0].flags == proto::drop_spawn::sourced);
        CHECK(named(a, 1200).empty());  // once
        a.Receive(proto::DropAsk{3, kGrave});
        CHECK(named(a, 1300).size() == 1);  // again for a player who came in
        CHECK(named(a, 1400).empty());
    }
    WorldSync plain;  // no seed, or every token at its Skulltula: nothing to name
    GraveWalk(plain, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    CHECK(named(plain, 1100).empty());
}

TEST_CASE("world: the owed drop of a seed's Gold Skulltula is the item its killer's game named") {
    CoopGoldMode::ResetForTest();
    TokensMoved seed;
    for (const std::uint64_t word_at : {std::uint64_t{1300}, std::uint64_t{9000}}) {  // before it is due, and after
        CAPTURE(word_at);
        WorldSync b;
        CopyGoesWithNoDeath(b);
        std::uint64_t t = 1100;
        while (b.MadeTokens().empty() && t < 20000) {
            t += 100;
            if (t == word_at) b.Receive(Named("Obj_Hookshot_GS"));
            GraveWalk(b, t * kMs, {});
        }
        REQUIRE(b.MadeTokens().size() == 1);
        CHECK(t >= word_at);
        CHECK(t >= 1100 + WorldSync::kTokenOwedUs / 1000);
        CHECK(b.MadeTokens()[0].name == "Obj_Hookshot_GS");
        // Taken here: gone for the group, and the Skulltula's key is ours to write.
        b.BindMadeToken(kGoldHash, 0x300);
        const Seen item = Thing(0x300, 0, std::nullopt, "Obj_Hookshot_GS", kGoldAt);
        GraveWalk(b, (t += 100) * kMs, {item});
        GraveWalk(b, (t += 100) * kMs, {item});
        std::size_t breaks = 0;
        std::vector<std::uint64_t> keys;
        for (int i = 0; i < 20; ++i) {
            const auto out = GraveWalk(b, (t += 100) * kMs, {});
            breaks += Sent<proto::WorldBreak>(out).size();
            keys.insert(keys.end(), out.token_keys.begin(), out.token_keys.end());
        }
        CHECK(breaks == 1);
        REQUIRE(keys.size() == 1);
        CHECK(keys[0] == kGoldHash);
    }
}

TEST_CASE("world: an owed seed item is not made when taken first, for another Skulltula's name, or for a wrong actor") {
    CoopGoldMode::ResetForTest();
    TokensMoved seed;
    for (int kind = 0; kind < 3; ++kind) {
        CAPTURE(kind);
        WorldSync b;
        CopyGoesWithNoDeath(b);
        if (kind == 0) {
            b.Receive(Named("Obj_Hookshot_GS"));
            GraveWalk(b, 1200 * kMs, {});
            b.TakenKey(kGoldHash);
        } else if (kind == 1) {
            auto other = Named("Obj_Hookshot_GS");
            other.source.value = 0x1234;  // no Gold Skulltula
            b.Receive(other);
        } else {
            b.Receive(Named("Enemy_Moblin"));
        }
        for (std::uint64_t t = 1300; t <= 12000; t += 100) GraveWalk(b, t * kMs, {});
        CHECK(b.MadeTokens().empty());
    }
}

TEST_CASE("world: Shared: a Skulltula killed in another game whose copy here made no token gets one made here") {
    CoopGoldMode::ResetForTest();
    WorldSync b;
    CopyGoesWithNoDeath(b);
    for (std::uint64_t t = 1200; t < 1100 + WorldSync::kTokenOwedUs / 1000; t += 100) {
        GraveWalk(b, t * kMs, {});
        CHECK(b.MadeTokens().empty());  // not yet: B's own death may still make it
    }
    const auto due = GraveWalk(b, (1100 + WorldSync::kTokenOwedUs / 1000) * kMs, {});
    REQUIRE(b.MadeTokens().size() == 1);
    CHECK(b.MadeTokens()[0].placement == kGoldHash);
    CHECK(b.MadeTokens()[0].actor == 0);
    // The director made it: bound, then it shows in the walk and is that placement's token.
    b.BindMadeToken(kGoldHash, 0x300);
    CHECK(b.MadeTokens()[0].actor == 0x300);
    std::uint64_t t = 5200;
    GraveWalk(b, t * kMs, {Token(0x300, kGoldAt)});
    GraveWalk(b, (t += 100) * kMs, {Token(0x300, kGoldAt)});
    // Our player takes it: one break with the placement's id, and its two keys to write here.
    std::vector<proto::WorldBreak> sent;
    std::vector<std::uint64_t> keys;
    for (int i = 0; i < 20; ++i) {
        const auto out = GraveWalk(b, (t += 100) * kMs, {});
        for (const auto& k : Sent<proto::WorldBreak>(out)) sent.push_back(k);
        keys.insert(keys.end(), out.token_keys.begin(), out.token_keys.end());
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].hash == CoopWorld::TokenId(kGoldHash));
    REQUIRE(keys.size() == 1);
    CHECK(keys[0] == kGoldHash);
}

TEST_CASE("world: Shared: our own copy's death made the token in time: none is made, and its keys are the game's") {
    CoopGoldMode::ResetForTest();
    WorldSync b;
    CopyGoesWithNoDeath(b);
    GraveWalk(b, 1500 * kMs, {Token(0x200)});  // the game's own, by the Skulltula's place
    for (std::uint64_t t = 1600; t <= 9000; t += 100) {
        GraveWalk(b, t * kMs, {Token(0x200)});
    }
    CHECK(b.MadeTokens().empty());
    CHECK(b.Removes().empty());
    // Taken: the break goes, no key is written by us (the game's own pickup sets them).
    std::vector<std::uint64_t> keys;
    std::size_t breaks = 0;
    for (std::uint64_t t = 9100; t <= 11000; t += 100) {
        const auto out = GraveWalk(b, t * kMs, {});
        breaks += Sent<proto::WorldBreak>(out).size();
        keys.insert(keys.end(), out.token_keys.begin(), out.token_keys.end());
    }
    CHECK(breaks == 1);
    CHECK(keys.empty());
}

TEST_CASE("world: Shared: our game makes its own token after ours was made: the second one is deleted") {
    CoopGoldMode::ResetForTest();
    WorldSync b;
    CopyGoesWithNoDeath(b);
    std::uint64_t t = 1100;
    while (b.MadeTokens().empty() && t < 20000) {
        GraveWalk(b, (t += 100) * kMs, {});
    }
    REQUIRE(b.MadeTokens().size() == 1);
    b.BindMadeToken(kGoldHash, 0x300);
    GraveWalk(b, (t += 100) * kMs, {Token(0x300, kGoldAt)});
    // A late death replay here: the game's own token next to ours.
    GraveWalk(b, (t += 100) * kMs, {Token(0x300, kGoldAt), Token(0x400, kGoldAt)});
    GraveWalk(b, (t += 100) * kMs, {Token(0x300, kGoldAt), Token(0x400, kGoldAt)});
    const auto removes = b.Removes();
    CHECK(Has(removes, 0x400));
    CHECK_FALSE(Has(removes, 0x300));
}

TEST_CASE("world: Shared: a token another player took before ours was due is never made") {
    CoopGoldMode::ResetForTest();
    WorldSync b;
    CopyGoesWithNoDeath(b);
    GraveWalk(b, 1500 * kMs, {});
    b.TakenKey(kGoldHash);  // the placement's key came 1 through the flag sync
    for (std::uint64_t t = 1600; t <= 9000; t += 100) {
        GraveWalk(b, t * kMs, {});
    }
    CHECK(b.MadeTokens().empty());
    // And one owed after the take is refused.
    b.OweToken(kGoldHash, kGoldAt, 9000 * kMs);
    GraveWalk(b, 20000 * kMs, {});
    CHECK(b.MadeTokens().empty());
}

TEST_CASE("world: a scene change forgets an owed token (the keys say the rest)") {
    CoopGoldMode::ResetForTest();
    WorldSync b;
    CopyGoesWithNoDeath(b);
    GraveWalk(b, 1200 * kMs, {}, "Spot_Field");
    GraveWalk(b, 20000 * kMs, {}, "Spot_Field");
    CHECK(b.MadeTokens().empty());
}

TEST_CASE("world: Not shared: nothing is owed, a token taken here sends no break, and another's break is ignored") {
    CoopGoldMode::ResetForTest();
    CoopGoldMode::SetChoice(CoopGoldMode::Mode::own);
    CoopGoldMode::OnConnection();
    CoopGoldMode::OnHosting();
    REQUIRE(CoopGoldMode::NotShared());
    WorldSync b;
    CopyGoesWithNoDeath(b);
    for (std::uint64_t t = 1200; t <= 9000; t += 100) {
        GraveWalk(b, t * kMs, {});
    }
    CHECK(b.MadeTokens().empty());

    WorldSync a;
    GraveWalk(a, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(a, 1100 * kMs, {Token(0x200)});
    std::size_t breaks = 0;
    for (std::uint64_t t = 1200; t <= 3000; t += 100) {
        breaks += Sent<proto::WorldBreak>(GraveWalk(a, t * kMs, {})).size();
    }
    CHECK(breaks == 0);

    WorldSync c;
    GraveWalk(c, 1000 * kMs, {Thing(0x100, kGoldHash, 1, kGold, kGoldAt)});
    GraveWalk(c, 1100 * kMs, {Token(0x200)});
    c.Receive(BreakOf(CoopWorld::TokenId(kGoldHash), 0, kGrave));
    GraveWalk(c, 1200 * kMs, {Token(0x200)});
    CHECK(c.Removes().empty());
    CoopGoldMode::ResetForTest();
}

namespace {
// The game's key list (GameFlagStore over a fixed Bool64bitKey list): a key not listed reads nothing and its
// write is refused, with the queue never busy (fix-token-key-refused-0143).
class GameKeyList final : public coop::host::FlagStore {
public:
    explicit GameKeyList(std::vector<std::uint64_t> keys) : listed(keys.begin(), keys.end()) {}
    std::set<std::uint64_t> listed;
    std::set<std::uint64_t> set;
    int refused = 0;
    std::optional<proto::FlagEntry> read(coop::host::FlagKey key) override {
        if (!listed.contains(key.key)) {
            return std::nullopt;
        }
        return proto::FlagEntry(key, proto::FlagKind::boolean, set.contains(key.key) ? 1u : 0u);
    }
    bool write(const proto::FlagEntry& e) override {
        if (!listed.contains(e.key.key)) {
            ++refused;
            return false;
        }
        set.insert(e.key.key);
        return true;
    }
};
// Key64 flags; the first `refuse` writes fail (the game's queue busy, issue 175).
class BusyKeyStore final : public coop::host::FlagStore {
public:
    std::map<std::uint64_t, std::uint32_t> keys;
    int refuse = 0;
    int writes = 0;
    bool last_refused = false;
    bool busy(coop::host::FlagKey) override { return last_refused; }  // a refusal here is the queue being full
    std::optional<proto::FlagEntry> read(coop::host::FlagKey key) override {
        const auto it = keys.find(key.key);
        if (it == keys.end()) {
            return std::nullopt;
        }
        return proto::FlagEntry(key, proto::FlagKind::boolean, it->second);
    }
    bool write(const proto::FlagEntry& e) override {
        ++writes;
        last_refused = refuse > 0;
        if (refuse > 0) {
            --refuse;
            return false;
        }
        keys[e.key.key] = e.value;
        return true;
    }
};
}  // namespace

TEST_CASE("world: a made token's key write the game refuses is tried again (review of f36a8852)") {
    CoopWorld::TakeTokenKeys();  // nothing left from another test
    constexpr std::uint64_t kPlacement = 0x032f42f523be6425ull;

    SUBCASE("written at once: one line, nothing queued") {
        BusyKeyStore game;
        const std::string line = CoopWorld::WriteTokenKeys(game, {kPlacement, 0});
        CHECK(line.find("2 of its 2 keys written (0 were set)") != std::string::npos);
        CHECK(game.keys[kPlacement] == 1);
        CHECK(game.keys[coop::host::gold_skulltula_twin(kPlacement)] == 1);
        CHECK(CoopWorld::TakeTokenKeys().empty());
    }
    SUBCASE("refused three times: queued again until both keys are set") {
        BusyKeyStore game;
        game.refuse = 3;
        CoopWorld::QueueTokenKeys(kPlacement);
        std::vector<std::string> lines;
        int frames = 0;
        for (auto jobs = CoopWorld::TakeTokenKeys(); !jobs.empty(); jobs = CoopWorld::TakeTokenKeys()) {
            ++frames;
            REQUIRE(frames < 10);
            REQUIRE(jobs.size() == 1);
            CHECK(jobs[0].placement == kPlacement);
            if (std::string line = CoopWorld::WriteTokenKeys(game, jobs[0]); !line.empty()) {
                lines.push_back(std::move(line));
            }
        }
        CHECK(game.keys[kPlacement] == 1);
        CHECK(game.keys[coop::host::gold_skulltula_twin(kPlacement)] == 1);
        CHECK(frames == 3);  // frame 1: both refused; frame 2: one refused, one written; frame 3: the last
        REQUIRE(lines.size() == 2);  // the first refusal and the end, no line for the silent retry
        CHECK(lines[0].find("refused: trying again") != std::string::npos);
        CHECK(lines[1].find("after a retry") != std::string::npos);
    }
    SUBCASE("refused for good: given up after kTokenKeyTries, with a line") {
        BusyKeyStore game;
        game.refuse = 1 << 20;
        CoopWorld::QueueTokenKeys(kPlacement);
        int frames = 0;
        std::string last;
        for (auto jobs = CoopWorld::TakeTokenKeys(); !jobs.empty(); jobs = CoopWorld::TakeTokenKeys()) {
            ++frames;
            REQUIRE(frames <= CoopWorld::kTokenKeyTries);
            if (std::string line = CoopWorld::WriteTokenKeys(game, jobs[0]); !line.empty()) {
                last = std::move(line);
            }
        }
        CHECK(frames == CoopWorld::kTokenKeyTries);
        CHECK(last.find("given up") != std::string::npos);
        CHECK(game.keys.empty());
    }
    SUBCASE("a key already set is not written again") {
        BusyKeyStore game;
        game.keys[kPlacement] = 1;
        const std::string line = CoopWorld::WriteTokenKeys(game, {kPlacement, 0});
        CHECK(line.find("1 of its 2 keys written (1 were set)") != std::string::npos);
        CHECK(game.writes == 1);
    }
    SUBCASE("a key the game does not have is named once, never asked again (fix-token-key-refused-0143)") {
        // The game's own key list has only the placement: the twin cannot be read and its queue has room.
        GameKeyList game({kPlacement});
        CoopWorld::QueueTokenKeys(kPlacement);
        auto jobs = CoopWorld::TakeTokenKeys();
        REQUIRE(jobs.size() == 1);
        const std::string line = CoopWorld::WriteTokenKeys(game, jobs[0]);
        CHECK(line.find("1 of its 2 keys written (0 were set), key ") != std::string::npos);
        CHECK(line.find("is not in the game's key list") != std::string::npos);
        CHECK(CoopWorld::TakeTokenKeys().empty());  // no retry
        CHECK(game.set.count(kPlacement) == 1);
    }
    SUBCASE("nothing reads (no flag manager yet): a refusal, tried again, never named missing (review)") {
        // GameFlagStore with no manager: read() is empty, write() refused, busy() false.
        class NoManager final : public coop::host::FlagStore {
        public:
            std::optional<proto::FlagEntry> read(coop::host::FlagKey) override { return std::nullopt; }
            bool write(const proto::FlagEntry&) override { return false; }
        } game;
        CoopWorld::QueueTokenKeys(kPlacement);
        auto jobs = CoopWorld::TakeTokenKeys();
        REQUIRE(jobs.size() == 1);
        const std::string line = CoopWorld::WriteTokenKeys(game, jobs[0]);
        CHECK(line.find("2 refused: trying again") != std::string::npos);
        CHECK(line.find("not in the game's key list") == std::string::npos);
        jobs = CoopWorld::TakeTokenKeys();
        REQUIRE(jobs.size() == 1);
        CHECK(jobs[0].placement == kPlacement);
        CHECK(jobs[0].tries == 1);
        CoopWorld::TakeTokenKeys();
    }
}

TEST_CASE("world: a made token sets the two keys the game's own pickup sets, for all 100 placements "
          "(fix-token-key-refused-0143)") {
    CoopWorld::TakeTokenKeys();
    // The game's key list holds each placement and its twin (bit 1 flipped), as the Kakariko tree one
    // (...fc9 and ...fcb, docs/items.md) and the player logs show: with "key + 2" every placement whose bit 1
    // is 1 (50 of them, among them the Deku Tree's f2e27d6a27026acf and df73f3739cef466b and Zora's River's
    // 78ae4fd90b3cfaaa) wrote 1 key and had the other refused 300 times.
    std::vector<std::uint64_t> listed;
    int bit1 = 0;
    for (const std::uint64_t p : coop::host::gold_skulltula_keys()) {
        listed.push_back(p);
        listed.push_back(coop::host::gold_skulltula_twin(p));
        bit1 += (p & 2u) != 0 ? 1 : 0;
    }
    CHECK(coop::host::gold_skulltula_keys().size() == 100);
    CHECK(bit1 == 50);
    GameKeyList game(listed);
    for (const std::uint64_t p : coop::host::gold_skulltula_keys()) {
        CAPTURE(p);
        const std::uint64_t twin = coop::host::gold_skulltula_twin(p);
        CHECK(twin != p);
        CHECK_FALSE(CoopWorld::IsGoldSkulltulaKey(twin));  // no placement is another's twin
        CHECK(CoopWorld::GoldPlacementOfKey(twin) == p);
        CHECK(CoopWorld::GoldPlacementOfKey(p) == p);
        const std::string line = CoopWorld::WriteTokenKeys(game, {p, 0});
        CHECK(line.find("2 of its 2 keys written (0 were set)") != std::string::npos);
        CHECK(game.set.count(p) == 1);
        CHECK(game.set.count(twin) == 1);
    }
    CHECK(game.set.size() == 200);
    CHECK(game.refused == 0);
    CHECK(CoopWorld::TakeTokenKeys().empty());
    // The three placements of the reports, named from the placement table.
    CHECK(CoopWorld::GoldPlacementOfKey(0xf2e27d6a27026acdull) == 0xf2e27d6a27026acfull);  // InsideTheDekuTree
    CHECK(CoopWorld::GoldPlacementOfKey(0xdf73f3739cef4669ull) == 0xdf73f3739cef466bull);  // InsideTheDekuTree
    CHECK(CoopWorld::GoldPlacementOfKey(0x78ae4fd90b3cfaa8ull) == 0x78ae4fd90b3cfaaaull);  // ZoraRiver
    CHECK(CoopWorld::GoldPlacementOfKey(0x6a8d9b2373d08fc9ull) == 0x6a8d9b2373d08fcbull);  // KakarikoVillage tree
}

// ------------------------------------------------- randomizer gold twins (row 484)

namespace {

// OOTRR v0.9.0 pot_slice/twin.rs KINDS (13 kinds) + SUFFIX "_Gold".
constexpr std::array<const char*, 13> kTwins{
    "Obj_Pot_A_01_Gold",       "Obj_Pot_A_02_Gold",       "Obj_Pot_A_03_Gold",
    "Obj_Pot_A_04_Gold",       "Obj_Pot_A_05_Gold",       "Obj_Pot_A_06_Gold",
    "Obj_Pot_A_07_Gold",       "Obj_Pot_A_08_Gold",       "Obj_BrokenBox_A_01_Gold",
    "Obj_BrokenBox_A_03_Gold", "Obj_Kokiri_Beehive_A_01_Gold", "Obj_LiftRock_A_01_Gold",
    "Obj_Plant_Grass_A_01_Gold",
};

} // namespace

TEST_CASE("rando twins: a gold twin is a world object, never a breakable the objects sync shares or deletes") {
    for (const char* name : kTwins) {
        CAPTURE(name);
        CHECK(CoopWorld::IsGoldTwin(name));
        CHECK_FALSE(CoopWorld::IsBreakable(name));
        CHECK(CoopWorld::IsWorldObject(name));  // the walk feeds it to WorldSync
        CHECK_FALSE(CoopObjects::IsShared(name));  // no copy, no kills-late delete
        CHECK_FALSE(CoopWorld::IsMovable(name));
        CHECK_FALSE(CoopWorld::IsFaller(name));
        CHECK_FALSE(CoopWorld::IsRoller(name));
        CHECK_FALSE(CoopWorld::IsGrassActor(name));  // never the grass delete
        CHECK_FALSE(CoopWorld::IsShifter(name));
        CHECK_FALSE(CoopWorld::IsLyingKey(name));
    }
    for (const char* name : {"Obj_Pot_A_01", "Obj_Plant_Grass_A_01", "Obj_Kokiri_Beehive_A_01", "Obj_Token_Gold",
                             "Enemy_Skulltula_Gold", "Obj_Rupee_Gold", "_Gold", "Obj_Pot_A_01_Gold_Respawn"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopWorld::IsGoldTwin(name));
    }
    // The base breakables stay shared as before.
    CHECK(CoopWorld::IsBreakable("Obj_Pot_A_01"));
    CHECK(CoopWorld::IsGrassActor("Obj_Plant_Grass_A_01"));
    CHECK(CoopObjects::IsShared("Obj_LiftRock_A_01"));
}

namespace {

bool LifeZeroTo(const WorldSync::Out& out, std::uint64_t address) {
    return std::any_of(out.lives.begin(), out.lives.end(),
                       [address](const auto& l) { return l.address == address && l.life == 0; });
}

} // namespace

TEST_CASE("rando twins: our gold twin broken here is sent once, as a pot's break") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
    Walk(w, 2000 * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
    std::size_t sent = 0;
    for (std::uint64_t t = 2100; t < 9000; t += 100) {
        const auto out = Walk(w, t * kMs, t < 2500 ? std::vector<Seen>{Thing(0x200, 0x484, 0, "Obj_Pot_A_01_Gold")}
                                                   : std::vector<Seen>{});
        for (const auto& b : Sent<proto::WorldBreak>(out)) {
            CHECK(b.hash == 0x484);
            CHECK(b.flags == 0);  // not kept: forgotten with the scene, as a pot's
            ++sent;
        }
        CHECK(out.lives.empty());  // the copy that broke here is the game's doing
    }
    CHECK(sent == 1);
    CHECK(w.Broken(0x484));
    CHECK_FALSE(Removed(w, 0x200));
}

TEST_CASE("rando twins: another game's break is made by life 0 here, again while it stands, never a delete") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
    Walk(w, 5000 * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
    w.Receive(BreakOf(0x484));
    const auto first = Walk(w, 5100 * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
    CHECK(LifeZeroTo(first, 0x200));
    CHECK(std::any_of(first.notes.begin(), first.notes.end(), [](const std::string& n) {
        return n.find("broken by another player: life 0 (a gold twin") != std::string::npos;
    }));
    // It does not break (a twin that took no life 0): written again each second, kFallerTries in all, then one line.
    int writes = 1;
    bool gave_up = false;
    for (std::uint64_t t = 5200; t < 30000; t += 100) {
        const auto out = Walk(w, t * kMs, {Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold")});
        writes += LifeZeroTo(out, 0x200) ? 1 : 0;
        for (const std::string& n : out.notes) {
            if (n.find("did not break on life 0") != std::string::npos) {
                CHECK_FALSE(gave_up);
                gave_up = true;
            }
        }
        CHECK_FALSE(Removed(w, 0x200));  // a delete would hide its item (row 484)
    }
    CHECK(writes == WorldSync::kFallerTries);
    CHECK(gave_up);
}

TEST_CASE("rando twins: a twin first seen after the break (late joiner, rejoin, room loaded later) breaks by life 0") {
    WorldSync w;
    // The server replays the scene's breaks on entry, before this game has seen the respawned twin.
    w.Receive(BreakOf(0x484));
    w.Receive(BreakOf(0x485));
    const std::vector<Seen> seen{Thing(0x200, 0x484, 1, "Obj_Pot_A_01_Gold"), Thing(0x210, 0x485, 1, "Obj_Pot_A_01")};
    const auto out = Walk(w, 1000 * kMs, seen);
    CHECK(LifeZeroTo(out, 0x200));  // the twin breaks itself: its item shows
    CHECK_FALSE(LifeZeroTo(out, 0x210));
    CHECK(std::any_of(out.notes.begin(), out.notes.end(), [](const std::string& n) {
        return n.find("broken before we saw it: life 0") != std::string::npos;
    }));
    bool said = std::any_of(out.notes.begin(), out.notes.end(),
                            [](const std::string& n) { return n.find("gold twins here") != std::string::npos; });
    for (std::uint64_t t = 1100; t < 9000; t += 100) {
        const auto later = Walk(w, t * kMs, seen);
        for (const std::string& n : later.notes) {
            if (n.find("gold twins here") != std::string::npos) {
                CHECK_FALSE(said);  // once a scene
                said = true;
            }
        }
        CHECK_FALSE(Removed(w, 0x200));
    }
    CHECK(said);
    CHECK(Removed(w, 0x210));  // the plain pot beside it is still deleted (no regression)
}

TEST_CASE("rando twins: our own twin that respawns while the scene is held is broken again, never 'back'") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x200, 0x484, 1, "Obj_LiftRock_A_01_Gold")});
    Walk(w, 1100 * kMs, {Thing(0x200, 0x484, 0, "Obj_LiftRock_A_01_Gold")});
    Walk(w, 1200 * kMs, {});
    Walk(w, 1300 * kMs, {});
    // Its room loads again 8 s later: the game made the twin whole (no saved row).
    const auto out = Walk(w, 9000 * kMs, {Thing(0x400, 0x484, 1, "Obj_LiftRock_A_01_Gold")});
    CHECK(Sent<proto::WorldBreak>(out).empty());  // no "restored": the break stays for everyone
    CHECK(w.Broken(0x484));
    CHECK(LifeZeroTo(out, 0x400));
    CHECK(std::any_of(out.notes.begin(), out.notes.end(), [](const std::string& n) {
        return n.find("broken here before (it came back): life 0") != std::string::npos;
    }));
    // A plain pot that comes back is still "back" (the _Respawn pot test above).
}

TEST_CASE("rando twins: a carried gold twin is sent as a pot's carry") {
    WorldSync w;
    Walk(w, 1000 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01_Gold")});
    Walk(w, 1100 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01_Gold", {1.5f, 2.0f, 3.0f})});
    const auto out = Walk(w, 1200 * kMs, {Thing(0x100, 0x11, 1, "Obj_Pot_A_01_Gold", {2.0f, 2.0f, 3.0f})});
    CHECK_FALSE(Sent<proto::WorldMove>(out).empty());
}
