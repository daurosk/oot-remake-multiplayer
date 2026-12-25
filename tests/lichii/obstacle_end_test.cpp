// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the own end of an obstacle another player ended (lichii/hook/coop_obstacle_end.cpp, issue 177).
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_fairy.h"
#include "coop_logic_set.h"
#include "coop_obstacle_end.h"
#include "coop_torch_flame.h"

namespace {

namespace e = CoopObstacleEnd;
using e::End;

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kActor = 0x100000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* b = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            b[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = b[i];
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T v) {
        Write(address, &v, sizeof v);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

struct World {
    FakeGuest g;
    e::Ender ender;
    std::uint64_t now = 1000;
    int mallocs = 0;

    World() { g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent); }
    // A frame of the svc caller: the first call that is not our malloc.
    std::optional<CoopPuppet::Call> Frame() {
        now += 33;
        std::optional<CoopPuppet::Call> got;
        auto call = ender.Step(g, false, 0, now);
        for (int i = 0; call && i < 8; ++i) {
            std::uint64_t result = 0;
            if (call->function == kMain + CoopLogicSet::addr::kMalloc) {
                ++mallocs;
                CHECK(call->x[0] == e::addr::kBlockSize);
                result = kBlock;
            } else if (!got) {
                got = call;
            }
            call = ender.Step(g, true, result, now);
        }
        return got;
    }
    void Want(End end) { ender.Want({{kActor, end, {1.0f, 2.0f, 3.0f}}}, kMain, now); }
    // The actor the game's execute finds: [[[node + 8] + 8] + 0x1f0] (main+0xc70e70).
    std::uint64_t ActorOf(std::uint64_t node) {
        return g.Get<std::uint64_t>(g.Get<std::uint64_t>(g.Get<std::uint64_t>(node + 8) + 8) + 0x1f0);
    }
};

}  // namespace

TEST_CASE("obstacle end: which obstacle ends how") {
    CHECK(e::EndOf("Obj_InsideTheDekuTree_SpiderWeb_A_01") == End::burn);
    CHECK(e::EndOf("Obj_InsideGanonCastle_SpiderWeb_A_01") == End::burn);
    CHECK(e::EndOf("Obj_ShadowTemple_InteractiveSpiderWebParts_A_01") == End::part);
    CHECK(e::EndOf("WallCrack") == End::burst);
    CHECK(e::EndOf("Obj_FireTemple_CrackFloor_A_01") == End::burst);
    CHECK(e::EndOf("Obj_BrokenRock_A_02") == End::burst);
    CHECK(e::EndOf("Obj_RedIce_A_09") == End::melt);
    CHECK(e::EndOf("Obj_Ice_A_01") == End::thaw);
    CHECK(e::EndOf("Obj_InsideTheDekuTree_FallingFloor_A_02") == End::fall);
    CHECK(e::EndOf("Obj_InsideTheDekuTree_FallingFloor_A_03") == End::none);  // no AI in its pack
    CHECK(e::EndOf("Obj_RedIce_A_03") == End::none);                          // nor in this one
    CHECK(e::EndOf("Obj_RedIce_A_09") == End::melt);
    CHECK(e::EndOf("Obj_ShadowTemple_FallingFloor_A_03") == End::none);
    CHECK(e::EndOf("Obj_TBox_A_01") == End::none);
    CHECK(e::EndOf("Obj_Heart_Piece") == End::none);
    CHECK(e::EndOf("Land_Deku_SpiderWebProp_A_01") == End::none);
}

TEST_CASE("obstacle end: a wall is asked to die of a life of 0, again every 100 ms while asked") {
    World w;
    CHECK(!w.Frame());
    CHECK(w.mallocs == 0);  // nothing taken: nothing made
    w.Want(End::burst);
    const auto call = w.Frame();
    REQUIRE(call);
    CHECK(call->function == kMain + e::addr::kDeath);
    CHECK(w.ActorOf(call->x[0]) == kActor);
    CHECK(w.g.Get<std::uint32_t>(w.g.Get<std::uint64_t>(call->x[0] + 0x20)) == 10);
    CHECK(!w.Frame());
    CHECK(!w.Frame());
    CHECK(!w.Frame());
    CHECK(w.Frame());
    CHECK(w.mallocs == 1);
    w.ender.Want({}, kMain, w.now);
    w.now += 200;
    CHECK(!w.Frame());
}

TEST_CASE("obstacle end: the bridge gets the falling pieces' own message, to itself") {
    World w;
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, 77);
    w.Want(End::fall);
    const auto call = w.Frame();
    REQUIRE(call);
    CHECK(call->function == kMain + e::addr::kFall);
    CHECK((w.g.Get<std::uint32_t>(call->x[0] + 0x18) & 1) == 1);  // the receiver is given
    CHECK(w.g.Get<std::uint32_t>(call->x[0] + 0x20) == 77);
    CHECK(w.ActorOf(call->x[0]) == kActor);
    // No receiver: nothing sent.
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, ~0u);
    w.now += 200;
    CHECK(!w.Frame());
}

TEST_CASE("obstacle end: red ice gets the blue fire's message that names it") {
    World w;
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, 78);
    w.Want(End::melt);
    w.Frame();
    CHECK(!w.Frame());  // no placement: no name, nothing sent
    w.g.Put<std::uint64_t>(kActor + e::addr::kActorPlacement, 0x200000);
    w.g.Put<std::uint64_t>(0x200000 + e::addr::kPlacementName, 0x201000);  // the Ice Cavern's "1", "3", "4"
    const auto call = w.Frame();
    REQUIRE(call);
    CHECK(call->function == kMain + e::addr::kBlueFire);
    const std::uint64_t node = call->x[0];
    // As the execute reads them (main+0x28eafb0).
    const auto at = [&w, node](std::uint64_t input) { return w.g.Get<std::uint64_t>(node + input); };
    CHECK(w.g.Get<std::uint32_t>(at(0x20)) == e::kBlueFireMessage);
    CHECK(w.g.Get<std::uint32_t>(w.g.Get<std::uint64_t>(at(0x28))) == 78);
    CHECK(w.g.Get<std::array<float, 3>>(at(0x30)) == std::array<float, 3>{1.0f, 2.0f, 3.0f});
    CHECK(w.g.Get<std::uint64_t>(at(0x38)) == 0x201000);
    CHECK(w.g.Get<std::uint8_t>(at(0x48)) == 0);
    CHECK(w.g.Get<float>(at(0x50)) == -1.0f);
    CHECK(w.ActorOf(node) == kActor);
}

TEST_CASE("obstacle end: red ice placed with no name is named by an empty name, and not as a fixed target") {
    World w;
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, 78);
    w.g.Put<std::uint64_t>(kActor + e::addr::kActorPlacement, 0x200000);  // its name pointer is null
    w.g.Put<std::uint8_t>(kBlock + e::addr::kEmptyName, 0x55);            // a fresh malloc is not zeroed
    w.Want(End::melt);
    const auto call = w.Frame();
    REQUIRE(call);
    CHECK(call->function == kMain + e::addr::kBlueFire);
    const std::uint64_t node = call->x[0];
    const auto name = w.g.Get<std::uint64_t>(w.g.Get<std::uint64_t>(node + 0x38));
    CHECK(name == kBlock + e::addr::kEmptyName);
    CHECK(w.g.Get<std::uint8_t>(name) == 0);
    CHECK(w.g.Get<std::uint8_t>(w.g.Get<std::uint64_t>(node + 0x48)) == 0);  // a fixed "" is refused by the ice
    // The ice keeps the pointer: another ask through the same block leaves it empty.
    w.now += 200;
    w.Want(End::burst);
    REQUIRE(w.Frame());
    CHECK(w.g.Get<std::uint8_t>(name) == 0);
    CHECK(w.ActorOf(node) == kActor);
}

TEST_CASE("obstacle end: the log says once that an end was asked, or could not be") {
    World w;
    w.ender.Want({{kActor, End::melt, {}, 0x1234}}, kMain, w.now);
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, ~0u);
    w.Frame();
    w.Frame();
    CHECK(w.ender.TakeNotes() == std::vector<std::string>{"obstacle 0x1234: could not be asked to melt"});
    w.g.Put<std::uint32_t>(kActor + e::addr::kActorTransceiver, 78);
    w.g.Put<std::uint64_t>(kActor + e::addr::kActorPlacement, 0x200000);
    REQUIRE(w.Frame());
    w.now += 200;
    REQUIRE(w.Frame());
    CHECK(w.ender.TakeNotes() == std::vector<std::string>{"obstacle 0x1234: asked to melt"});
}

TEST_CASE("obstacle end: a web is lit by the torch's own ignite, unless it burns or has no chemistry") {
    namespace f = CoopTorchFlame::addr;
    World w;
    w.Want(End::burn);
    w.Frame();
    CHECK(!w.Frame());  // no chemistry
    const std::uint64_t parts = kActor + 0x1000, chem = kActor + 0x2000, holder = kActor + 0x3000,
                        element = kActor + 0x4000;
    w.g.Put<std::uint64_t>(kActor + f::kActorParts, parts);
    w.g.Put<std::uint64_t>(parts + f::kPartsChemistry, chem);
    w.g.Put<std::uint64_t>(chem + f::kChemActor, kActor);
    w.g.Put<std::int32_t>(chem + f::kChemNodeOffset, 0x20);
    w.g.Put<std::uint64_t>(chem + f::kChemHead + f::kNodeNext, holder + 0x20);
    w.g.Put<std::uint64_t>(holder + f::kHolderElement, element);
    w.g.Put<std::uint64_t>(holder + 0x20 + f::kNodeNext, chem + f::kChemHead);
    w.g.Put<std::uint8_t>(element + f::kElementFlags, 4);
    const auto call = w.Frame();
    REQUIRE(call);
    CHECK(call->function == kMain + f::kIgnite);
    CHECK(w.ActorOf(call->x[0]) == kActor);
    w.g.Put<std::uint8_t>(element + f::kElementState, 1);
    w.now += 200;
    CHECK(!w.Frame());  // it burns
}

TEST_CASE("obstacle end: nothing is asked of an actor that went, or after the walks stopped") {
    World w;
    w.Want(End::burst);
    w.Frame();
    w.g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, 0);
    CHECK(!w.Frame());
    w.g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
    w.now += 3000;
    CHECK(!w.Frame());
}
