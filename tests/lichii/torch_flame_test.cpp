// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the flame of a torch another player lit (lichii/hook/coop_torch_flame.cpp, sync-holes p6).
#include <doctest/doctest.h>

#include <array>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_fairy.h"
#include "coop_logic_probe.h"
#include "coop_logic_set.h"
#include "coop_room_objects.h"
#include "coop_switch_share.h"
#include "coop_torch_flame.h"

namespace {

namespace f = CoopTorchFlame;
namespace p = CoopLogicProbe::addr;
namespace proto = coop::protocol;

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kTorch = 0x100000;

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

// A torch actor: present, its parts at +0x1000 with a live logic (one input plug ForceControl) and a chemistry
// component whose ring has two elements, the first one not a fuel, as the game's walk skips it.
struct Torch {
    FakeGuest& g;
    std::uint64_t at;
    std::uint64_t Parts() const { return at + 0x1000; }
    std::uint64_t Chem() const { return at + 0x8000; }
    std::uint64_t Element(int i) const { return at + 0x9000 + 0x1000 * static_cast<std::uint64_t>(i); }

    Torch(FakeGuest& guest, std::uint64_t address) : g(guest), at(address) {
        g.Put<std::uint32_t>(at + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
        g.Put<std::uint64_t>(at + p::kActorLogic, Parts());
        const std::uint64_t base = Parts();
        g.Put<std::uint64_t>(base + p::kLogicInner, base + 0x1000);
        g.Put<std::uint64_t>(base + 0x1000 + p::kLogicState, 5);
        g.Put<std::uint64_t>(base + 0x1000 + p::kLogicTable, base + 0x2000);
        g.Put<std::uint64_t>(base + 0x2000 + p::kTableRootHolder, base + 0x3000);
        g.Put<std::uint64_t>(base + 0x3000 + p::kRoot, base + 0x4000);
        g.Put<std::uint32_t>(base + 0x4000 + p::kKey, proto::flag_hash("ForceControl") ^ 7u);
        g.Put<std::uint8_t>(base + 0x4000 + p::kType, CoopLogicSet::kInputType);
        g.Put<std::uint64_t>(base + 0x4000 + p::kValue, base + 0x5000);
        g.Put<std::uint64_t>(base + f::addr::kPartsChemistry, Chem());
        g.Put<std::uint64_t>(Chem() + f::addr::kChemActor, at);
        constexpr std::int32_t kPlace = 0x20;  // the node's place in its holder
        g.Put<std::int32_t>(Chem() + f::addr::kChemNodeOffset, kPlace);
        std::uint64_t node = Chem() + f::addr::kChemHead;
        for (int i = 0; i < 2; ++i) {
            const std::uint64_t holder = at + 0xc000 + 0x100 * static_cast<std::uint64_t>(i);
            g.Put<std::uint64_t>(node + f::addr::kNodeNext, holder + kPlace);
            g.Put<std::uint64_t>(holder + f::addr::kHolderElement, Element(i));
            node = holder + kPlace;
        }
        g.Put<std::uint64_t>(node + f::addr::kNodeNext, Chem() + f::addr::kChemHead);
        g.Put<std::uint8_t>(Element(0) + f::addr::kElementState, 1);  // burns, but bit 2 of its flags is off
        g.Put<std::uint8_t>(Element(1) + f::addr::kElementFlags, 4);
    }
    void Burn(bool on) { g.Put<std::uint8_t>(Element(1) + f::addr::kElementState, on ? 1 : 0); }
    void RoomDrives(bool on) { g.Put<std::uint8_t>(Parts() + 0x5000, on ? 1 : 0); }
};

const CoopRoomObjects::SwitchPlug* Line(const char* scene, const char* name, std::array<float, 3> at) {
    const auto lines = CoopRoomObjects::SwitchPlugsOf(scene, name, at);
    REQUIRE(lines.size() == 1);
    return lines[0];
}
const CoopRoomObjects::SwitchPlug* Timed() {
    return Line("ZoraDomain", "Obj_CandleStick_TimeExtinguish_A_01", {-14.3f, 103.8f, 17.8f});
}
const CoopRoomObjects::SwitchPlug* Board() {
    return Line("ShadowTemple", "Obj_ShadowTemple_SpikeBoard_A_01", {-186.7f, 41.3f, -66.8f});
}

enum class Did { nothing, ignite, extinguish };

struct World {
    FakeGuest g;
    f::Flame flame;
    std::uint64_t now = 1000;
    std::vector<std::string> notes;
    int mallocs = 0;

    // A frame of the calc thread: every call the flame asks, run as the game would (no fire of its own here).
    Did Frame() {
        now += 33;
        Did did = Did::nothing;
        auto call = flame.Step(g, false, 0, now);
        for (int i = 0; call && i < 8; ++i) {
            std::uint64_t result = 0;
            if (call->function == kMain + CoopLogicSet::addr::kMalloc) {
                ++mallocs;
                result = kBlock;
            } else {
                // The node's way to the actor, as both executes read it.
                CHECK(call->x[0] == kBlock);
                const auto owner = g.Get<std::uint64_t>(call->x[0] + 8);
                const auto holder = g.Get<std::uint64_t>(owner + 8);
                CHECK(g.Get<std::uint64_t>(holder + 0x1f0) == kTorch);
                if (call->function == kMain + f::addr::kIgnite) did = Did::ignite;
                if (call->function == kMain + f::addr::kExtinguish) did = Did::extinguish;
                CHECK(did != Did::nothing);
            }
            call = flame.Step(g, true, result, now);
        }
        for (auto& n : flame.TakeNotes()) notes.push_back(n);
        return did;
    }
    void Want(const CoopRoomObjects::SwitchPlug* line) {
        flame.Want(line ? std::vector<f::Torch>{{kTorch, line}} : std::vector<f::Torch>{}, kMain, now);
    }
    // The malloc's frame, so the next one may ask.
    void Warm() {
        Frame();
        REQUIRE(mallocs == 1);
    }
    // `ms` of a hold that stays on (a walk every ~100 ms). How many frames asked something.
    int Run(const CoopRoomObjects::SwitchPlug* line, std::uint64_t ms) {
        int asked = 0;
        for (const std::uint64_t end = now + ms; now < end;) {
            Want(line);
            for (int i = 0; i < 3; ++i) asked += Frame() != Did::nothing;
        }
        return asked;
    }
    bool Said(const char* text) const {
        for (const auto& n : notes) {
            if (n.find(text) != std::string::npos) return true;
        }
        return false;
    }
};

}  // namespace

TEST_CASE("torch flame: whether a torch burns is read as the game's own Burning plug is made") {
    FakeGuest g;
    Torch t(g, kTorch);
    CHECK(f::Burns(g, kTorch) == std::optional<bool>(false));  // the first element burns but is no fuel
    t.Burn(true);
    CHECK(f::Burns(g, kTorch) == std::optional<bool>(true));
    for (const std::uint16_t off : {0x04, 0x10}) {
        g.Put<std::uint16_t>(t.Element(1) + f::addr::kElementStateWord, off);
        CHECK(f::Burns(g, kTorch) == std::optional<bool>(false));
    }
    g.Put<std::uint16_t>(t.Element(1) + f::addr::kElementStateWord, 1);
    CHECK(f::Burns(g, kTorch) == std::optional<bool>(true));
    // Another actor's component, or none: not read.
    g.Put<std::uint64_t>(t.Chem() + f::addr::kChemActor, kTorch + 8);
    CHECK_FALSE(f::Burns(g, kTorch).has_value());
    g.Put<std::uint64_t>(t.Parts() + f::addr::kPartsChemistry, 0);
    CHECK_FALSE(f::Burns(g, kTorch).has_value());
}

TEST_CASE("torch flame: idle and solo: nothing held asks the game for nothing") {
    World w;
    Torch t(w.g, kTorch);
    for (int i = 0; i < 5; ++i) CHECK(w.Frame() == Did::nothing);
    CHECK(w.Run(nullptr, 1000) == 0);
    CHECK(w.mallocs == 0);
}

TEST_CASE("torch flame: lit when the hold starts, put out when it ends") {
    World w;
    Torch t(w.g, kTorch);
    w.Want(Timed());
    w.Warm();
    CHECK(w.Frame() == Did::ignite);
    CHECK(w.Frame() == Did::ignite);  // asked until its element burns
    t.Burn(true);
    CHECK(w.Run(Timed(), 5000) == 0);
    CHECK(w.Said("lit for another player"));
    // The lighter's went out: ours is put out, until its element is out.
    w.Want(nullptr);
    CHECK(w.Frame() == Did::extinguish);
    CHECK(w.Frame() == Did::extinguish);
    t.Burn(false);
    CHECK(w.Run(nullptr, 1000) == 0);
    CHECK_FALSE(w.Said("did not go out"));
}

TEST_CASE("torch flame: ours goes out by its own timer a moment before the lighter's off arrives: not lit again") {
    World w;
    Torch t(w.g, kTorch);
    w.Want(Timed());
    w.Warm();
    CHECK(w.Frame() == Did::ignite);
    t.Burn(true);
    w.Run(Timed(), 1000);
    t.Burn(false);
    CHECK(w.Run(Timed(), f::kRelightMs - 300) == 0);
    w.Want(nullptr);
    CHECK(w.Run(nullptr, 1000) == 0);
}

TEST_CASE("torch flame: the lighter lit theirs again: ours is lit again once it stayed out under the hold") {
    World w;
    Torch t(w.g, kTorch);
    w.Want(Timed());
    w.Warm();
    CHECK(w.Frame() == Did::ignite);
    t.Burn(true);
    w.Run(Timed(), 1000);
    t.Burn(false);
    CHECK(w.Run(Timed(), f::kRelightMs + 300) > 0);
    t.Burn(true);
    CHECK(w.Run(Timed(), 1000) == 0);
    w.Want(nullptr);
    CHECK(w.Frame() == Did::extinguish);
}

TEST_CASE("torch flame: our own player's torch is never lit or put out") {
    World w;
    Torch t(w.g, kTorch);
    t.Burn(true);
    CHECK(w.Run(Timed(), 1000) == 0);
    CHECK(w.Run(nullptr, 1000) == 0);
    CHECK_FALSE(w.Said("lit for another player"));
}

TEST_CASE("torch flame: a hold that ends and starts again at once: the fire is still the other player's") {
    World w;
    Torch t(w.g, kTorch);
    w.Want(Timed());
    w.Warm();
    CHECK(w.Frame() == Did::ignite);
    t.Burn(true);
    w.Run(Timed(), 500);
    w.Want(nullptr);
    CHECK(w.Frame() == Did::extinguish);
    w.Run(Timed(), 500);  // held again before the fire was out
    w.Want(nullptr);
    CHECK(w.Frame() == Did::extinguish);
}

TEST_CASE("torch flame: a torch the room's graph drives is the room's: no call of ours") {
    World w;
    Torch t(w.g, kTorch);
    t.RoomDrives(true);
    CHECK(w.Run(Timed(), 1000) == 0);
    t.RoomDrives(false);
    CHECK(w.Run(Timed(), 100) > 0);
    t.Burn(true);
    w.Run(Timed(), 100);
    t.RoomDrives(true);  // the room is solved: its torches stay lit
    CHECK(w.Run(nullptr, 1000) == 0);
}

TEST_CASE("torch flame: a torch that takes no fire is asked for a second at most, once a hold") {
    World w;
    Torch t(w.g, kTorch);
    CHECK(w.Run(Timed(), 1500) > 0);
    CHECK(w.Said("took no fire"));
    CHECK(w.Run(Timed(), 3000) == 0);
    CHECK(w.Run(nullptr, 200) == 0);
    CHECK(w.Run(Timed(), 200) > 0);  // a new hold asks again
}

TEST_CASE("torch flame: a spike board burns away: lit once a hold, never put out") {
    World w;
    Torch t(w.g, kTorch);
    CHECK(w.Run(Board(), 100) > 0);
    t.Burn(true);
    CHECK(w.Run(Board(), 1000) == 0);
    w.Want(nullptr);
    CHECK(w.Run(nullptr, 1000) == 0);  // still burning: left to burn away
    t.Burn(false);
    CHECK(w.Run(Board(), 100) > 0);
    t.Burn(true);
    w.Run(Board(), 200);
    t.Burn(false);
    CHECK(w.Run(Board(), f::kRelightMs + 1000) == 0);
}

TEST_CASE("torch flame: a torch whose room went is dropped, no walk for long ends the holds") {
    World w;
    Torch t(w.g, kTorch);
    w.Want(Timed());
    w.Warm();
    CHECK(w.Frame() == Did::ignite);
    t.Burn(true);
    w.Run(Timed(), 200);
    // The walks stop (a load) with the torch still there: the hold is over, the fire goes out.
    w.now += f::kWantMs + 100;
    CHECK(w.Frame() == Did::extinguish);
    // The actor is deleted: nothing is asked of it.
    w.g.Put<std::uint32_t>(kTorch + CoopFairy::addr::kActorState, 0);
    CHECK(w.Frame() == Did::nothing);
    CHECK(w.Run(Timed(), 1000) == 0);
}

TEST_CASE("torch flame: no memory for the node block: no flame, said once") {
    f::Flame flame;
    FakeGuest g;
    Torch t(g, kTorch);
    flame.Want({{kTorch, Timed()}}, kMain, 1000);
    REQUIRE(flame.Step(g, false, 0, 1000).has_value());
    CHECK_FALSE(flame.Step(g, true, 0, 1000).has_value());
    CHECK_FALSE(flame.Step(g, false, 0, 1033).has_value());
    CHECK(flame.TakeNotes().size() == 1);
}

// fix-trial-torch-burns-shield-0153: another player's shield may take no fire in our game.
TEST_CASE("torch flame: a refused fire is the game's own extinguish request on every element in use, asked each frame") {
    FakeGuest g;
    Torch t(g, kTorch);
    const auto request = [&](int i) { return g.Get<std::uint8_t>(t.Element(i) + f::addr::kElementExtinguish); };
    const auto forget = [&] {  // the element's update ends: main+0x72c644
        for (const int i : {0, 1}) g.Put<std::uint8_t>(t.Element(i) + f::addr::kElementExtinguish, 0xff);
    };
    forget();
    CHECK(f::RefuseFire(g, kTorch) == 0);  // neither element is in use: nothing written
    CHECK(request(0) == 0xff);
    CHECK(request(1) == 0xff);
    g.Put<std::uint16_t>(t.Element(1) + f::addr::kElementStateWord, f::addr::kElementInUse);
    const auto before = g.bytes;
    CHECK(f::RefuseFire(g, kTorch) == 1);
    CHECK(request(0) == 0xff);
    CHECK(request(1) == 0);
    auto after = g.bytes;  // that byte only
    after[t.Element(1) + f::addr::kElementExtinguish] = 0xff;
    CHECK(after == before);
    forget();
    CHECK(f::RefuseFire(g, kTorch) == 1);  // asked again the next frame
    CHECK(request(1) == 0);
    forget();
    g.Put<std::uint64_t>(t.Chem() + f::addr::kChemActor, kTorch + 8);  // another actor's component
    CHECK(f::RefuseFire(g, kTorch) == 0);
    CHECK(request(1) == 0xff);
    CHECK(f::RefuseFire(g, 0x700000) == 0);  // no chemistry
}
