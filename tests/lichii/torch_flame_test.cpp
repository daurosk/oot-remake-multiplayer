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
#include "coop_puppet_sound.h"
#include "coop_switch_share.h"
#include "coop_torch_flame.h"
#include "coop_torch_look.h"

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

// --- timed-torch-seen: a torch that is not held shows its flame as a picture (coop_torch_look.h) ---

namespace {

namespace lk = CoopTorchLook;

const CoopRoomObjects::SwitchPlug* Plain() {
    return Line("SpiritTemple", "Obj_CandleStick_A_02", {-17.4f, 104.7f, -47.3f});
}

struct LookWorld {
    FakeGuest g;
    Torch t{g, kTorch};
    lk::Look look;
    std::uint64_t now = 1000;
    std::vector<std::string> notes;
    std::map<std::uint64_t, std::string> playing;  // by handle
    std::uint32_t serial = 0;
    bool no_key = false;
    std::map<std::uint64_t, std::array<float, 12>> placed;  // by handle: the matrix the game was given for it
    std::uint64_t to_place = 0;                              // an effect started and not placed yet
    static constexpr std::uint64_t kEvents = 0x600000;       // the one pool of events, 0x200 each

    LookWorld() {
        g.Put<std::uint64_t>(kMain + CoopBurnLook::addr::kPoolBases, 0x5f0000);
        g.Put<std::uint64_t>(kMain + CoopBurnLook::addr::kPoolStrides, 0x5f1000);
        g.Put<std::uint64_t>(0x5f0000, kEvents);
        g.Put<std::uint64_t>(0x5f1000, 0x200);
        const std::array<float, 3> at{10.0f, 20.0f, 30.0f};
        const std::array<float, 9> turn{0, 0, 1, 0, 1, 0, -1, 0, 0};  // a quarter turn
        g.Put(kTorch + CoopPuppet::addr::kActorPosition, at);
        g.Put(kTorch + CoopPuppet::addr::kActorRotation, turn);
        namespace sa = CoopPuppetSound::addr;
        g.Put<std::uint64_t>(t.Parts() + sa::kPartsXLink, 0x500000);
        g.Put<std::uint64_t>(0x500000 + sa::kXLinkEffectUser, 0x510000);
        g.Put<std::uint64_t>(0x510000 + sa::kUserResource, 0x520000);
        g.Put<std::uint64_t>(0x520000 + sa::kResourceAccessor, 0x530000);
    }
    std::string Text(std::uint64_t at) {
        std::string s;
        for (char c = 0; (c = g.Get<char>(at)) != 0; ++at) s += c;
        return s;
    }
    // A frame: "+Key" for each start and "-Key" for each stop of an effect that plays, as the game would run them.
    std::string Frame(std::uint64_t ms = 33) {
        now += ms;
        std::string did;
        auto call = look.Step(g, false, 0, now);
        for (int i = 0; call && i < 32; ++i) {
            std::uint64_t result = 0;
            // The very next call places what was started: an effect with no matrix shows nothing at the torch.
            const bool place = call->function == kMain + lk::addr::kSetMatrix;
            CHECK(place == (to_place != 0));
            if (place) {
                CHECK(call->x[0] == to_place);
                CHECK(call->x[2] + 0xc <= kBlock + lk::Look::kBlockSize);
                CHECK(g.Get<std::array<float, 3>>(call->x[2]) == std::array<float, 3>{1, 1, 1});
                placed[to_place] = g.Get<std::array<float, 12>>(call->x[1]);
                if (playing.contains(to_place)) {
                    g.Put(kEvents + 0x200 * g.Get<std::uint16_t>(to_place + 2) + lk::addr::kEventMatrix, placed[to_place]);
                }
                to_place = 0;
            } else if (call->function == kMain + CoopLogicSet::addr::kMalloc) {
                CHECK(call->x[0] == lk::Look::kBlockSize);  // all we write fits in what we asked
                result = kBlock;
            } else if (call->function == kMain + lk::addr::kStart) {
                CHECK(call->x[2] + 0x10 <= kBlock + lk::Look::kBlockSize);
                CHECK(call->x[0] == 0x500000);
                CHECK(call->x[3] == 2);
                CHECK(g.Get<std::uint16_t>(call->x[2] + 2) == 0xffff);  // empty handles, as the game's own
                CHECK(g.Get<std::uint16_t>(call->x[2] + 0xa) == 0xffff);
                const std::string key = Text(g.Get<std::uint64_t>(call->x[1]));
                if (!no_key) {
                    g.Put<std::uint8_t>(call->x[2], 0);
                    ++serial;
                    g.Put<std::uint16_t>(call->x[2] + 2, static_cast<std::uint16_t>(serial));
                    g.Put<std::uint32_t>(call->x[2] + 4, serial);
                    g.Put<std::uint32_t>(kEvents + 0x200 * serial + CoopBurnLook::addr::kEventSerial, serial);
                    playing[call->x[2]] = key;
                }
                to_place = call->x[2];
                did += "+" + key + " ";
            } else {
                CHECK(call->function == kMain + lk::addr::kStop);  // never an ignite: our asker would ask
                if (playing.contains(call->x[0])) did += "-" + playing[call->x[0]] + " ";
                playing.erase(call->x[0]);
            }
            call = look.Step(g, true, result, now);
        }
        CHECK_FALSE(call);
        for (auto& n : look.TakeNotes()) notes.push_back(n);
        return did;
    }
    void Want(const CoopRoomObjects::SwitchPlug* shown, const CoopRoomObjects::SwitchPlug* held = nullptr) {
        std::vector<f::Torch> s, h;
        if (shown != nullptr) s.push_back({kTorch, shown});
        if (held != nullptr) h.push_back({kTorch, held});
        look.Want(s, h, kMain, now);
    }
};

}  // namespace

TEST_CASE("torch look: a timed torch another player lit burns as a picture and goes out with theirs") {
    LookWorld w;
    CHECK(w.Frame().empty());  // solo: nothing read, nothing asked
    CHECK(w.look.Idle());
    w.Want(Timed());
    CHECK(w.Frame() == "+Ignite +Burn ");
    CHECK(w.Frame().empty());
    CHECK(f::Burns(w.g, kTorch) == std::optional<bool>(false));  // no fire: the plug and the asker see nothing
    w.Want(nullptr);
    CHECK(w.Frame() == "-Burn -Ignite +Extinguish ");
    CHECK(w.Frame().empty());
    CHECK(w.Frame(lk::kSmokeMs) == "-Extinguish ");
    CHECK(w.look.Idle());
    CHECK(w.playing.empty());
}

TEST_CASE("torch look: a plain torch and a Lens torch use the chemistry's own flame key") {
    for (const auto* line : {Plain(), Line("ShadowTemple", "Obj_CandleStick_GlassTruth_A_02", {9.0f, 89.6f, 44.6f})}) {
        LookWorld w;
        w.Want(line);
        CHECK(w.Frame() == "+Chemical_FireStart +Chemical_Fire ");
        w.Want(nullptr);
        CHECK(w.Frame() == "-Chemical_Fire -Chemical_FireStart ");
        CHECK(w.look.Idle());
    }
}

TEST_CASE("torch look: each effect is placed where the game itself puts it, and the log says where it plays") {
    LookWorld timed;  // its AI: the actor's turn, the bottom of its capsule
    timed.Want(Timed());
    timed.Frame();
    REQUIRE(timed.placed.size() == 2);
    for (const auto& kv : timed.placed) {
        const auto& m = kv.second;
        CHECK(m[2] == 1.0f);
        CHECK(m[8] == -1.0f);
        CHECK(m[3] == doctest::Approx(10.0f));
        CHECK(m[7] == doctest::Approx(21.2f));
        CHECK(m[11] == doctest::Approx(30.0f));
    }
    timed.notes.clear();
    timed.Want(Timed());
    timed.Frame(lk::kCheckMs);
    timed.Frame();
    REQUIRE(timed.notes.size() == 1);
    CHECK(timed.notes[0].ends_with("the flame plays at 10.00 21.20 30.00"));

    LookWorld plain;  // the chemistry: no turn, the bottom of the same capsule
    plain.Want(Plain());
    plain.Frame();
    REQUIRE(plain.placed.size() == 2);
    for (const auto& kv : plain.placed) {
        auto m = kv.second;
        CHECK(m[7] == doctest::Approx(21.2f));
        m[7] = 0;
        CHECK(m == std::array<float, 12>{1, 0, 0, 10, 0, 1, 0, 0, 0, 0, 1, 30});
    }
    plain.notes.clear();
    for (std::uint32_t i = 1; i <= plain.serial; ++i) {  // the game ended them
        plain.g.Put<std::uint32_t>(LookWorld::kEvents + 0x200 * i + CoopBurnLook::addr::kEventSerial, 0);
    }
    plain.Want(Plain());
    plain.Frame(lk::kCheckMs);
    REQUIRE(plain.notes.size() == 1);
    CHECK(plain.notes[0].ends_with("the flame shown for another player ended by itself"));
}

TEST_CASE("torch look: never two flames on one torch") {
    LookWorld w;
    w.t.Burn(true);  // our own player's burns there
    w.Want(Timed());
    CHECK(w.Frame().empty());
    w.t.Burn(false);  // it goes out first, theirs still burns
    CHECK(w.Frame() == "+Ignite +Burn ");
    w.t.Burn(true);  // our player lights the same torch: the game's own flame alone, no smoke
    CHECK(w.Frame() == "-Burn -Ignite ");
    CHECK(w.Frame().empty());
}

TEST_CASE("torch look: a torch that becomes held keeps the picture until its real fire burns") {
    LookWorld w;
    w.Want(Timed());
    CHECK(w.Frame() == "+Ignite +Burn ");
    w.Want(nullptr, Timed());
    CHECK(w.Frame().empty());
    w.t.Burn(true);
    CHECK(w.Frame() == "-Burn -Ignite ");
    // Held from the start: the real flame's work alone.
    LookWorld h;
    h.Want(nullptr, Timed());
    CHECK(h.Frame().empty());
    CHECK(h.look.Idle());
}

TEST_CASE("torch look: the room's own drive, a load, a torch gone and a key that plays nothing") {
    LookWorld w;
    w.t.RoomDrives(true);
    w.Want(Timed());
    CHECK(w.Frame().empty());
    w.t.RoomDrives(false);
    CHECK(w.Frame() == "+Ignite +Burn ");
    w.Frame(f::kWantMs + 100);  // no walk: a load
    CHECK(w.playing.empty());
    CHECK(w.look.Idle());

    LookWorld gone;
    gone.Want(Timed());
    CHECK(gone.Frame() == "+Ignite +Burn ");
    gone.g.Put<std::uint32_t>(kTorch + CoopFairy::addr::kActorState, 0);
    CHECK(gone.Frame() == "-Burn -Ignite ");  // the handles' serials keep a stale stop harmless
    CHECK(gone.look.Idle());

    LookWorld none;
    none.no_key = true;
    none.Want(Timed());
    CHECK(none.Frame() == "+Ignite +Burn ");
    CHECK(none.Frame().empty());  // not asked again
    CHECK(none.notes.size() == 1);
}

TEST_CASE("torch look: a set's torches show one by one") {
    LookWorld w;
    constexpr std::uint64_t kOther = 0x200000;
    Torch other{w.g, kOther};
    w.g.Put<std::uint64_t>(other.Parts() + CoopPuppetSound::addr::kPartsXLink, 0x500000);
    w.Want(Timed());
    CHECK(w.Frame() == "+Ignite +Burn ");
    w.look.Want({{kTorch, Timed()}, {kOther, Timed()}}, {}, kMain, w.now);
    CHECK(w.Frame() == "+Ignite +Burn ");
    CHECK(w.playing.size() == 4);
    w.look.Want({{kOther, Timed()}}, {}, kMain, w.now);
    CHECK(w.Frame() == "-Burn -Ignite +Extinguish ");
    CHECK(w.playing.size() == 3);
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
