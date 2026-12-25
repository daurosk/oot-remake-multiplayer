// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for another player's pressed switch looking pressed on ours (lichii/hook/coop_switch_look.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_eye_switch.h"
#include "coop_fairy.h"
#include "coop_logic_probe.h"
#include "coop_logic_set.h"
#include "coop_ocarina.h"
#include "coop_pivot.h"
#include "coop_room_objects.h"
#include "coop_switch_look.h"

namespace {

using CoopSwitchLook::Kind;
namespace a = CoopPivot::ai;
namespace p = CoopLogicProbe::addr;
namespace proto = coop::protocol;

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kActor = 0x100000;
constexpr std::uint64_t kSetS32 = kMain + 0x111;
constexpr std::uint64_t kSetBool = kMain + 0x222;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* b = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            b[i] = it == bytes.end() ? std::uint8_t{0} : it->second;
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
    void Text(std::uint64_t address, std::string_view s) {
        Write(address, s.data(), s.size());
        Put<char>(address + s.size(), '\0');
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// A switch actor: present, named, one AI graph whose board has `s32` and `bools`, one unwired input plug BootUp.
struct Switch {
    FakeGuest g;
    CoopSwitchLook::Looker looker;
    std::string_view name;
    std::uint64_t now = 1000;
    std::vector<std::string> calls;  // what was asked of the game, in order

    static constexpr std::uint64_t kParts = kActor + 0x1000, kGraph = kActor + 0x20000, kBoard = kGraph + 0x800,
                                   kS32 = kGraph + 0xa00, kBools = kGraph + 0xb00, kBootUp = kActor + 0x6000,
                                   kOnState = kActor + 0x6010;

    Switch(std::string_view actor, const std::vector<std::string>& s32, const std::vector<std::string>& bools)
        : name(actor), s32_(s32), bools_(bools) {
        g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
        g.Put<std::uint64_t>(kActor + CoopFairy::addr::kActorName, kActor + 0xf000);
        g.Text(kActor + 0xf000, actor);
        g.Put<std::uint64_t>(kActor + a::kActorComponents, kParts);
        g.Put<std::uint64_t>(kActor + p::kActorLogic, kParts);
        Logic();
        Graph();
    }
    void Logic() {
        const std::uint64_t inner = kActor + 0x3000, table = kActor + 0x4000, holder = kActor + 0x4800, root = kActor + 0x5000;
        g.Put<std::uint64_t>(kParts + p::kLogicInner, inner);
        g.Put<std::uint64_t>(inner + p::kLogicState, 5);
        g.Put<std::uint64_t>(inner + p::kLogicTable, table);
        g.Put<std::uint64_t>(table + p::kTableRootHolder, holder);
        g.Put<std::uint64_t>(holder + p::kRoot, root);
        g.Put<std::uint32_t>(root + p::kKey, proto::flag_hash("BootUp") ^ 7u);
        g.Put<std::uint8_t>(root + p::kType, CoopLogicSet::kInputType);
        g.Put<std::uint64_t>(root + p::kValue, kBootUp);
        const std::uint64_t on = kActor + 0x5800;  // its output
        g.Put<std::uint64_t>(root + p::kLeft, on);
        g.Put<std::uint32_t>(on + p::kKey, proto::flag_hash("OnState") ^ 7u);
        g.Put<std::uint8_t>(on + p::kType, CoopLogicProbe::kBool);
        g.Put<std::uint64_t>(on + p::kValue, kOnState);
    }
    void On(std::uint8_t v) { g.Put<std::uint8_t>(kOnState, v); }
    void Graph() {
        const std::uint64_t ai = kActor + 0x10000, list = ai + 0x100, entries = ai + 0x200, entry = ai + 0x300,
                            runner = ai + 0x400, state_at = ai + 0x500, state = ai + 0x600, items = ai + 0x700,
                            node = ai + 0x800, nodes = ai + 0x900, file = kGraph + 0x100, raw = kGraph + 0x200,
                            names = kGraph + 0x600, vtable = kGraph + 0xd00;
        g.Put<std::uint64_t>(kParts + a::kComponentObjAi, ai);
        g.Put<std::uint64_t>(ai + a::kObjAiRunners, list);
        g.Put<std::uint32_t>(list, 1);
        g.Put<std::uint64_t>(list + a::kRunnersEntries, entries);
        g.Put<std::uint64_t>(entries, entry);
        g.Put<std::uint64_t>(entry + a::kEntryRunner, runner);
        g.Put<std::uint64_t>(runner + a::kRunnerState, state_at);
        g.Put<std::uint64_t>(state_at, state);
        g.Put<std::int32_t>(state + a::kStateCount, 1);
        g.Put<std::uint64_t>(state + a::kStateNodes, items);
        g.Put<std::uint64_t>(items, node);
        g.Put<std::uint32_t>(items + 8, 3);
        g.Put<std::uint64_t>(node + a::kNodeGraph, kGraph);
        g.Put<std::uint64_t>(nodes, node);
        g.Put<std::uint64_t>(kGraph + a::kGraphFile, file);
        g.Put<std::uint64_t>(kGraph + a::kGraphBoard, kBoard);
        g.Put<std::uint32_t>(kGraph + a::kGraphNodeCount, 1);
        g.Put<std::uint64_t>(kGraph + a::kGraphNodes, nodes);
        g.Put<std::uint64_t>(file + a::kFileBytes, raw);
        g.Put<std::uint64_t>(file + a::kFileNames, names);
        g.Put<std::uint32_t>(raw + a::kBytesName, 0);
        g.Put<std::int32_t>(raw + a::kBytesStrings, 0x100);
        g.Text(raw + 0x100, "Switch.root");
        const auto ns = static_cast<std::uint16_t>(s32_.size()), nb = static_cast<std::uint16_t>(bools_.size());
        g.Put<std::uint16_t>(names + a::kNamesS32, ns);
        g.Put<std::uint16_t>(names + a::kNamesBool, nb);
        g.Put<std::uint16_t>(names + a::kNamesBool + 2, ns);
        std::uint32_t k = 0;
        for (const auto* group : {&s32_, &bools_}) {
            for (const std::string& key : *group) {
                const std::uint32_t off = 0x40 * (k + 1);
                g.Put<std::uint32_t>(names + a::kNamesEntries + 8 * k, off);
                g.Text(raw + 0x100 + off, key);
                ++k;
            }
        }
        g.Put<std::uint64_t>(kBoard, vtable);
        g.Put<std::uint64_t>(vtable + a::kVtS32Set, kSetS32);
        g.Put<std::uint64_t>(vtable + a::kVtBoolSet, kSetBool);
        g.Put<std::uint64_t>(kBoard + a::kBoardFile, file);
        g.Put<std::uint32_t>(kBoard + a::kBoardS32Count, ns);
        g.Put<std::uint64_t>(kBoard + a::kBoardS32Values, kS32);
        g.Put<std::uint32_t>(kBoard + a::kBoardBoolCount, nb);
        g.Put<std::uint64_t>(kBoard + a::kBoardBoolValues, kBools);
    }
    static constexpr std::uint64_t kAs = kActor + 0x40000, kAsSlots = kAs + 0x500, kSlotAt = kAs + 0x1000;
    // Its animation slots, each showing `commands`' text.
    void Slots(const std::vector<std::string>& commands) {
        using P = CoopOcarina::OcarinaProbe;
        static_assert(P::kAsComponent == a::kActorComponents);  // one list of components: Graph() set it
        g.Put<std::uint64_t>(kParts + P::kAsStep1, kAs + 0x100);
        g.Put<std::uint64_t>(kAs + 0x100 + P::kAsStep2, kAs + 0x200);
        g.Put<std::uint64_t>(kAs + 0x200 + P::kAsStep3, kAs + 0x300);
        g.Put<std::uint32_t>(kAs + 0x300 + P::kSlotCount, static_cast<std::uint32_t>(commands.size()));
        g.Put<std::uint64_t>(kAs + 0x300 + P::kSlotArray, kAsSlots);
        for (std::size_t i = 0; i < commands.size(); ++i) {
            g.Put<std::uint64_t>(kAsSlots + P::kSlotStride * i, kSlotAt + 0x100 * i);
            Shows(i, commands[i]);
        }
    }
    void Shows(std::size_t slot, std::string_view command) {
        const std::uint64_t at = kSlotAt + 0x100 * slot;
        g.Put<std::uint64_t>(at + CoopOcarina::OcarinaProbe::kSlotCommand, at + 0x80);
        g.Text(at + 0x80, command);
    }
    // Its button on the slider SwitchSlider, as both games' plates read (lane run NEXT2-295): data +0x64 is the pressed
    // end, -0.25, and +0x68 the up end, 0; heights count upwards. A motor pushes it up. A slope body is fixed to it by the
    // constraint Button. The offsets and setters are written out here: the module once had the two ends mixed up.
    static constexpr std::uint64_t kLimitMin = kActor + 0x60864, kLimitMax = kActor + 0x60868;
    static constexpr std::uint64_t kSetLimitMin = kMain + 0x38a2950, kSetLimitMax = kMain + 0x8302f0;
    static constexpr std::uint64_t kSlider = kActor + 0x60000, kButtonY = kSlider + 0x900 + 0x9c;
    static constexpr std::uint64_t kButton = kSlider + 0x900, kSlope = kSlider + 0xa00;
    bool motor = true;
    std::optional<float> stuck;  // a dynamic button that gets no further down than this
    bool ai = true;              // its AI turns it On when its button is at its pressed end
    void Slider() {
        namespace sl = CoopSwitchLook::slider;
        static_assert(sl::kActorParts == a::kActorComponents);  // one list of components
        const std::uint64_t constraint = kSlider + 0x400;
        g.Put<std::uint64_t>(kParts + sl::kPartPhysics, kSlider);
        g.Put<std::uint64_t>(kSlider + sl::kPhysics, kSlider + 0x100);
        g.Put<std::uint64_t>(kSlider + 0x100 + sl::kConstraintSet, kSlider + 0x200);
        g.Put<std::uint64_t>(kSlider + 0x200 + sl::kConstraints, kSlider + 0x300);
        g.Put<std::int32_t>(kSlider + 0x300 + sl::kListCount, 3);
        g.Put<std::uint64_t>(kSlider + 0x300 + sl::kListItems, kSlider + 0x340);
        g.Put<std::uint64_t>(kSlider + 0x340, kSlider + 0x360);
        g.Put<std::uint64_t>(kSlider + 0x348, kSlider + 0x3a0);
        g.Put<std::uint64_t>(kSlider + 0x350, kSlider + 0x3d0);
        g.Put<std::uint32_t>(kSlider + 0x360, proto::flag_hash("Other"));
        g.Put<std::uint32_t>(kSlider + 0x3a0, proto::flag_hash("SwitchSlider"));
        g.Put<std::uint64_t>(kSlider + 0x3a0 + sl::kItemConstraint, constraint);
        g.Put<std::uint64_t>(constraint + sl::kData, kSlider + 0x800);
        g.Put<std::uint64_t>(constraint + sl::kBodies[1], kButton);
        g.Put<std::uint32_t>(kSlider + 0x3d0, proto::flag_hash("Button"));
        g.Put<std::uint64_t>(kSlider + 0x3d0 + sl::kItemConstraint, kSlider + 0x600);
        g.Put<std::uint64_t>(kSlider + 0x600 + sl::kBodies[0], kSlope);
        g.Put<std::uint64_t>(kSlider + 0x600 + sl::kBodies[1], kButton);
        g.Put<float>(kLimitMin, -0.25f);
        g.Put<float>(kLimitMax, 0.0f);
        Rise();
    }
    // The game sets a body's motion type: 1 follows its bone, 2 is moved by the physics.
    void Motion(std::uint64_t body, std::uint32_t type) {
        g.Put<std::uint64_t>(body + CoopSwitchLook::slider::kBodyFlags, type == 1 ? 0x80 : 0);
    }
    std::uint32_t Motion(std::uint64_t body) {
        return g.Get<std::uint64_t>(body + CoopSwitchLook::slider::kBodyFlags) == 0x80 ? 1 : 2;
    }
    void Rise() {
        bool pushed = false;
        for (std::size_t i = 0; i < 3; ++i) {
            const auto at = g.Get<std::uint64_t>(kSlotAt + 0x100 * i + CoopOcarina::OcarinaProbe::kSlotCommand);
            pushed = pushed || (at != 0 && g.Get<char>(at + 7) == 'P');  // Button_Pushed
        }
        const float low = g.Get<float>(kLimitMin), high = g.Get<float>(kLimitMax);
        float y = high;
        if (Motion(kButton) == 1) {
            y = pushed ? -0.25f : 0.0f;
        } else if (low > high) {
            y = -0.11f;  // crossed ends: it hangs between them (NEXT2-295)
        } else if (stuck) {
            y = std::max(high, -*stuck);
        }
        g.Put<float>(kButtonY, 5.0f + y);
    }
    // The plate's AI, nobody on it: its button within DistanceThreshold_ToOn of the pressed end turns it On, which gives
    // the bodies back to the physics and puts the up end at the plate's own pressed end.
    void Ai() {
        if (!ai || ours || g.Get<float>(kButtonY) - 5.0f > g.Get<float>(kLimitMin) + 0.06f) return;
        ai = false;
        calls.push_back("AI On");
        Motion(kButton, 2);
        Motion(kSlope, 2);
        g.Put<float>(kLimitMax, -0.25f);
        Rise();
    }
    void Bool(std::size_t i, std::uint8_t v) { g.Put<std::uint8_t>(kBools + i, v); }

    bool ours = false;                        // our own player is on it too
    bool look_only = false;                   // the share only waits for it
    std::vector<CoopSwitchLook::Look> here;   // the other switches of the walk

    void Want(bool on) {
        std::vector<CoopSwitchLook::Look> looks;
        if (on) looks.push_back({kActor, name, ours, look_only});
        looker.Want(looks, here, kMain, now);
    }
    // One game frame; each call is done as the game would.
    void Frame() {
        now += 33;
        auto c = looker.Step(g, false, 0, now);
        for (int i = 0; i < 8 && c; ++i) {
            std::uint64_t result = 0;
            if (c->function == kSetS32) {
                calls.push_back(s32_[c->x[1]] + "=" + std::to_string(c->x[2]));
                g.Put<std::int32_t>(kS32 + 4 * c->x[1], static_cast<std::int32_t>(c->x[2]));
            } else if (c->function == kSetBool) {
                calls.push_back(bools_[c->x[1]] + "=" + std::to_string(c->x[2]));
                g.Put<std::uint8_t>(kBools + c->x[1], static_cast<std::uint8_t>(c->x[2]));
            } else if (c->function == kMain + CoopPuppet::addr::kMalloc) {
                result = kBlock;
            } else if (c->function == kMain + CoopPuppet::addr::kPlayAs) {
                std::string text;
                for (std::uint64_t at = g.Get<std::uint64_t>(kBlock + 8); g.Get<char>(at) != '\0'; ++at) {
                    text += g.Get<char>(at);
                }
                CHECK(g.Get<std::uint64_t>(kBlock) == kActor);
                const auto slot = g.Get<std::int32_t>(kBlock + 0x10);
                calls.push_back("AS " + text + (slot != 0 ? " on " + std::to_string(slot) : ""));
                // The game's slot keeps the pointer it was given.
                g.Put<std::uint64_t>(kSlotAt + 0x100 * static_cast<std::uint64_t>(slot) +
                                         CoopOcarina::OcarinaProbe::kSlotCommand,
                                     g.Get<std::uint64_t>(kBlock + 8));
            } else if (c->function == kSetLimitMin || c->function == kSetLimitMax) {
                const bool up = c->function == kSetLimitMax;
                CHECK(c->x[0] == kSlider + 0x400);
                char text[32];
                std::snprintf(text, sizeof text, "%s=%.2f", up ? "up_end" : "pressed_end", static_cast<double>(c->s0));
                calls.push_back(text);
                const float before = g.Get<float>(kLimitMax);
                g.Put<float>(up ? kLimitMax : kLimitMin, c->s0);
                if (up && (motor || c->s0 < before)) Rise();
            } else if (c->function == kMain + CoopSwitchLook::slider::kSetMotion) {
                CHECK((c->x[0] == kButton || c->x[0] == kSlope));
                calls.push_back((c->x[0] == kButton ? "button=" : "slope=") + std::to_string(c->x[1]));
                Motion(c->x[0], static_cast<std::uint32_t>(c->x[1]));
                if (motor || c->x[1] == 1) Rise();
            } else {
                calls.push_back("?");
            }
            c = looker.Step(g, true, result, now);
        }
        if (g.Get<std::uint64_t>(kParts + CoopSwitchLook::slider::kPartPhysics) == kSlider) Ai();
    }
    void Frames(int n, bool on) {
        for (int i = 0; i < n; ++i) {
            Want(on);
            Frame();
        }
    }

private:
    std::vector<std::string> s32_, bools_;
};

using Calls = std::vector<std::string>;

}  // namespace

TEST_CASE("switch look: a floor plate, a dive switch and a crystal are told once and stay on") {
    for (const auto& [actor, key] : {std::pair{"Obj_StepSwitch_A_01", "IsOn"}, std::pair{"Obj_StepSwitch_A_05", "IsOn"},
                                     std::pair{"Obj_DiveSwitch_A_01", "IsOn"},
                                     std::pair{"Obj_SwitchHit_A_02", "Active"}}) {
        CAPTURE(actor);
        Switch s(actor, {}, {"Other", key});
        s.Frames(5, true);
        CHECK(s.calls == Calls{std::string(key) + "=1"});
        CHECK(s.looker.TakeNotes().size() == 1);
        s.Frames(30, false);  // the other player left: as after a local press, it stays
        CHECK(s.calls.size() == 1);
    }
    // Pressed here already: nothing is asked, nothing is logged.
    Switch own("Obj_StepSwitch_A_01", {}, {"IsOn"});
    own.Bool(0, 1);
    own.Frames(5, true);
    CHECK(own.calls.empty());
    CHECK(own.looker.TakeNotes().empty());
}

TEST_CASE("switch look: an eye shuts, a rusty switch plays its press") {
    Switch eye("Obj_EyeSwitch_A_02", {}, {"isActive", "isInitActive"});
    eye.Frames(5, true);
    CHECK(eye.calls == Calls{"isActive=1", "isInitActive=1"});
    Switch hammer("Obj_HammerSwitch_A_01", {"CurrentState"}, {"IsFirstOn"});
    hammer.Bool(0, 1);
    hammer.Frames(5, true);
    CHECK(hammer.calls == Calls{"IsFirstOn=0", "CurrentState=1"});
    Switch down("Obj_HammerSwitch_A_01", {"CurrentState"}, {"IsFirstOn"});
    down.Bool(0, 1);
    down.g.Put<std::int32_t>(Switch::kS32, 2);
    down.Frames(5, true);
    CHECK(down.calls.empty());
}

TEST_CASE("switch look: a timed plate is held by its input and let go with the other player's") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Frames(3, true);
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 1);
    CHECK(s.calls.empty());
    s.Frames(3, false);
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    CHECK(s.calls == Calls{"ForceOff=1"});
    s.Bool(0, 0);  // its AI's Off branch clears it
    s.Frames(20, false);
    CHECK(s.calls.size() == 1);
    // Not cleared by the AI: cleared here, or it would end the next press.
    Switch stuck("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    stuck.Frames(3, true);
    stuck.Frames(20, false);
    CHECK(stuck.calls == Calls{"ForceOff=1", "ForceOff=0"});
    // Our own player stood on it during the hold: only the input is let go, its own time runs.
    Switch both("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    both.Frames(2, true);
    both.ours = true;
    both.Frames(2, true);
    both.ours = false;
    both.Frames(2, true);
    both.Frames(20, false);
    CHECK(both.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    CHECK(both.calls.empty());
    Switch weight("Obj_InsideJabu_Jabu_StepSwitch_A_03", {}, {});
    weight.Frames(3, true);
    CHECK(weight.g.Get<std::uint8_t>(Switch::kBootUp) == 1);
    // No walk for a while (a load): let go too.
    weight.now += CoopSwitchLook::kWantMs + 1;
    weight.Frame();
    CHECK(weight.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    CHECK(weight.calls.empty());
}

TEST_CASE("switch look: an input another switch of its kind shares is left alone") {
    constexpr std::string_view kName = "Obj_InsideJabu_Jabu_StepSwitch_A_03";
    constexpr std::uint64_t kOther = 0x200000;
    for (const bool shared : {true, false}) {
        CAPTURE(shared);
        Switch s(kName, {}, {});
        s.g.Put<std::uint32_t>(kOther + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
        const std::uint64_t parts = kOther + 0x1000, inner = kOther + 0x3000, table = kOther + 0x4000,
                            holder = kOther + 0x4800, root = kOther + 0x5000;
        s.g.Put<std::uint64_t>(kOther + p::kActorLogic, parts);
        s.g.Put<std::uint64_t>(parts + p::kLogicInner, inner);
        s.g.Put<std::uint64_t>(inner + p::kLogicState, 5);
        s.g.Put<std::uint64_t>(inner + p::kLogicTable, table);
        s.g.Put<std::uint64_t>(table + p::kTableRootHolder, holder);
        s.g.Put<std::uint64_t>(holder + p::kRoot, root);
        s.g.Put<std::uint32_t>(root + p::kKey, proto::flag_hash("BootUp") ^ 7u);
        s.g.Put<std::uint8_t>(root + p::kType, CoopLogicSet::kInputType);
        s.g.Put<std::uint64_t>(root + p::kValue, shared ? Switch::kBootUp : kOther + 0x6000);
        s.here = {{kActor, kName}, {kOther, kName}};
        s.Frames(3, true);
        CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == (shared ? 0 : 1));
    }
}

TEST_CASE("switch look: a timed eye shuts while the other's is shut, by its own animations") {
    Switch s("Obj_EyeSwitch_A_05", {}, {});
    s.Frames(10, true);
    CHECK(s.calls == Calls{"AS OnWait"});
    s.Frames(20, false);
    CHECK(s.calls == Calls{"AS OnWait", "AS OffWait"});
}

TEST_CASE("switch look: NEXT2-222: a told switch is kept awake a while, and again when it is let go") {
    Switch s("Obj_EyeSwitch_A_02", {}, {"isActive", "isInitActive"});
    CHECK(s.looker.Awake(s.now).empty());
    s.Want(true);  // before the first value is set: the game skips an eye's calc even in view
    CHECK(s.looker.Awake(s.now) == std::vector<std::uint64_t>{kActor});
    s.Frames(5, true);
    s.now += CoopSwitchLook::kAwakeMs;
    CHECK(s.looker.Awake(s.now).empty());
    Switch plate("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    plate.Frames(3, true);
    plate.now += CoopSwitchLook::kAwakeMs;
    CHECK(plate.looker.Awake(plate.now).empty());
    plate.Want(false);
    CHECK(plate.looker.Awake(plate.now) == std::vector<std::uint64_t>{kActor});
}

TEST_CASE("switch look: NEXT2-222: an eye still open a second after it was told is told again and shut") {
    Switch s("Obj_EyeSwitch_A_02", {}, {"isActive", "isInitActive"});
    s.Slots({"OffWait"});
    s.Frames(5, true);
    CHECK(s.calls == Calls{"isActive=1", "isInitActive=1"});
    s.looker.TakeNotes();
    s.Frames(40, true);  // its AI did not play it
    CHECK(s.calls == Calls{"isActive=1", "isInitActive=1", "AS OnWait"});
    const auto notes = s.looker.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("read back: isActive 1, isInitActive 1, animations OffWait") != std::string::npos);
    s.Frames(200, true);  // shut now: left alone
    CHECK(s.calls.size() == 3);
    // Put back by its own AI: told again, at most kRetells times.
    for (int i = 0; i < 20; ++i) {
        s.Bool(0, 0);
        s.Frames(40, true);
    }
    CHECK(s.calls.size() > 3);
    CHECK(s.calls.size() <= 3 + CoopSwitchLook::kRetells);
}

TEST_CASE("switch look: NEXT2-222: a timed plate the share only waits for is shown by its own animations") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.look_only = true;
    s.Frames(60, true);
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 0);  // (it would write OnState and raise our asker)
    CHECK(s.calls == Calls{"AS Button_Pushed on 2", "AS Lock_Locked on 1"});
    s.Frames(30, false);
    CHECK(s.calls == Calls{"AS Button_Pushed on 2", "AS Lock_Locked on 1", "AS Button_Wait on 2", "AS Lock_Wait on 1"});
    // Up again by our own player's press ending: shown down again.
    Switch again("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    again.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    again.look_only = true;
    again.Frames(5, true);
    again.Shows(2, "Button_Wait");
    again.Frames(40, true);
    CHECK(again.calls.size() == 3);
    CHECK(again.calls.back() == "AS Button_Pushed on 2");
    // Held from now on (our asker is gone): its input after all, and let go by it.
    s.calls.clear();
    s.Frames(5, true);
    s.look_only = false;
    s.Frames(5, true);
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 1);
    s.Frames(3, false);
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    // Jabu-Jabu's weight plate has no lock part.
    Switch weight("Obj_InsideJabu_Jabu_StepSwitch_A_03", {}, {});
    weight.Slots({"Wait", "Button_Wait"});
    weight.look_only = true;
    weight.Frames(5, true);
    weight.Frames(30, false);
    CHECK(weight.calls == Calls{"AS Button_Pushed on 1", "AS Button_Wait on 1"});
}

TEST_CASE("switch look: NEXT2-235: the button of a timed plate the share only waits for is held down by its slider") {
    const Calls down{"AS Button_Pushed on 2", "pressed_end=-1.25",    "button=1", "slope=1",
                     "up_end=-0.25",           "AS Lock_Locked on 1"};
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.Slider();
    s.look_only = true;
    s.Frames(60, true);
    CHECK(s.calls == down);  // (the up end last: at its own pressed end the AI would turn the plate On)
    CHECK(s.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    bool said = false;
    for (const auto& n : s.looker.TakeNotes()) said = said || n.find("button 0.25 of 0.25 m lower,") != std::string::npos;
    CHECK(said);
    // Let go: the pressed end only once the button is up.
    s.motor = false;
    s.calls.clear();
    s.Frames(30, false);
    CHECK(s.calls == Calls{"button=2", "slope=2", "up_end=0.00", "AS Button_Wait on 2", "AS Lock_Wait on 1"});
    s.motor = true;
    s.Rise();
    s.Frames(3, false);
    CHECK(s.calls.back() == "pressed_end=-0.25");
    s.Frames(200, false);
    CHECK(s.calls.size() == 6);
    // Pressed again while it comes up: down again, by the slider's own ends.
    s.Frames(60, true);
    s.motor = false;
    s.Frames(3, false);
    s.calls.clear();
    s.Frames(5, true);
    CHECK(s.calls == Calls{"button=1", "slope=1", "up_end=-0.25"});  // (its animation still shows it pressed)
    CHECK(s.g.Get<float>(Switch::kLimitMin) == -1.25f);
    s.ai = false;  // (its On is then our player's own)
    // Our own player steps on it: the slider is the game's own at once, for their press. The bodies stay as they are: the
    // game has them follow their bone too while a player stands on it.
    s.calls.clear();
    s.ours = true;
    s.Frames(5, true);
    CHECK(s.calls == Calls{"up_end=0.00", "pressed_end=-0.25"});
    // Off again, and nobody else on it: the physics' own again, even if the game did not see our player.
    s.ours = false;
    s.Frames(30, false);
    CHECK(s.Motion(Switch::kButton) == 2);
    CHECK(s.Motion(Switch::kSlope) == 2);
    // Held from now on: the slider first, then the input.
    Switch held("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    held.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    held.Slider();
    held.look_only = true;
    held.Frames(10, true);
    held.look_only = false;
    held.calls.clear();
    held.Frames(5, true);
    CHECK(held.calls == Calls{"button=2", "slope=2", "up_end=0.00", "pressed_end=-0.25"});
    CHECK(held.g.Get<std::uint8_t>(Switch::kBootUp) == 1);
}

TEST_CASE("switch look: NEXT2-238: a button the physics has again is made to follow its bone again, half down is said") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.Slider();
    s.look_only = true;
    s.Frames(10, true);
    s.Motion(Switch::kButton, 2);  // its AI: our own player stepped off
    s.Rise();
    s.Frames(60, true);
    CHECK(s.Motion(Switch::kButton) == 1);
    CHECK(s.g.Get<float>(Switch::kButtonY) == 4.75f);
    // And in between the slider alone holds it down.
    s.Motion(Switch::kButton, 2);
    s.Rise();
    CHECK(s.g.Get<float>(Switch::kButtonY) == 4.75f);
    CHECK(std::count(s.calls.begin(), s.calls.end(), "AI On") == 0);
    // Bodies that are not the physics' own are left alone, and a button most of the way down is not down.
    for (const float low : {0.14f, 0.18f}) {
        CAPTURE(low);
        Switch half("Obj_StepSwitch_A_02", {}, {"ForceOff"});
        half.Slots({"Wait", "Lock_Wait", "Button_Wait"});
        half.Slider();
        half.stuck = low;
        half.g.Put<std::uint64_t>(Switch::kButton + CoopSwitchLook::slider::kBodyFlags, 0x40);
        half.g.Put<std::uint64_t>(Switch::kSlope + CoopSwitchLook::slider::kBodyFlags, 0x40);
        half.look_only = true;
        half.Frames(60, true);
        CHECK(half.calls == Calls{"AS Button_Pushed on 2", "pressed_end=-1.25", "up_end=-0.25", "AS Lock_Locked on 1"});
        bool said = false;
        for (const auto& n : half.looker.TakeNotes()) said = said || n.find("(NOT DOWN)") != std::string::npos;
        CHECK(said);
    }
}

TEST_CASE("switch look: a button that stays down after the let-go keeps its pressed end away, but for our own player") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.Slider();
    const auto pressed_end = [&s] { return s.g.Get<float>(Switch::kLimitMin); };
    s.look_only = true;
    s.Frames(10, true);
    s.motor = false;
    s.Frames(200, false);  // stuck: at its pressed end the AI would turn it On
    CHECK(pressed_end() == -1.25f);
    // Its slider or its body not read for a while is not "up", and nothing is lost.
    const std::uint64_t data = Switch::kSlider + 0x400 + CoopSwitchLook::slider::kData;
    const std::uint64_t body = Switch::kSlider + 0x400 + CoopSwitchLook::slider::kBodies[1];
    for (const std::uint64_t at : {data, body}) {
        const auto was = s.g.Get<std::uint64_t>(at);
        s.g.Put<std::uint64_t>(at, 0);
        s.Frames(5, false);
        s.g.Put<std::uint64_t>(at, was);
        CHECK(pressed_end() == -1.25f);
    }
    SUBCASE("it comes up at last") {
        s.Rise();
        s.Frames(3, false);
    }
    SUBCASE("our own player steps on it") {
        s.ai = false;  // (its On is then our player's own)
        s.here = {{kActor, s.name, true}};
        s.Frames(2, false);
    }
    CHECK(pressed_end() == -0.25f);
    CHECK(s.g.Get<float>(Switch::kLimitMax) == 0.0f);
}

TEST_CASE("switch look: a crate left on a weight plate after the let-go is the plate's own press") {
    Switch s("Obj_InsideJabu_Jabu_StepSwitch_A_03", {}, {});
    s.Slots({"Button_Wait"});
    s.Slider();
    s.look_only = true;
    s.Frames(10, true);
    s.motor = false;
    const auto crate = [&s](float low) { s.g.Put<float>(Switch::kButtonY, 5.0f - low); };
    // At its pressed end only: not told from a button that has not moved yet.
    s.Frames(20, false);
    CHECK(s.g.Get<float>(Switch::kLimitMin) == -1.25f);
    CHECK(s.ai);
    // The crate pushes it on, below that end: the plate has its own end back, and its AI turns it On.
    crate(0.40f);
    s.Frames(2, false);
    CHECK(s.g.Get<float>(Switch::kLimitMin) == -0.25f);
    CHECK_FALSE(s.ai);
    CHECK(s.calls.back() == "AI On");
}

TEST_CASE("switch look: NEXT2-235: a plate whose slider is pressed by its own AI, or makes no sense, is left alone") {
    for (const float pressed : {0.0f, -50.0f, 0.25f}) {
        CAPTURE(pressed);
        Switch s("Obj_InsideJabu_Jabu_StepSwitch_A_03", {}, {});
        s.Slots({"Wait", "Button_Wait"});
        s.Slider();
        s.ai = false;
        s.g.Put<float>(Switch::kLimitMin, pressed);
        s.look_only = true;
        s.Frames(60, true);
        s.Frames(30, false);
        CHECK(s.calls == Calls{"AS Button_Pushed on 1", "AS Button_Wait on 1"});
    }
}

TEST_CASE("switch look: NEXT2-235 2b: a held plate whose input cannot be set is shown pressed all the same") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.Slider();
    s.g.Put<std::uint32_t>(kActor + 0x5000 + p::kKey, 0);  // no plug of that name
    s.Frames(60, true);
    CHECK(s.calls == Calls{"AS Button_Pushed on 2", "pressed_end=-1.25", "button=1", "slope=1", "up_end=-0.25", "AS Lock_Locked on 1"});
    s.calls.clear();
    s.Frames(30, false);
    CHECK(s.calls == Calls{"button=2", "slope=2", "up_end=0.00", "pressed_end=-0.25", "AS Button_Wait on 2",
                           "AS Lock_Wait on 1"});
}

TEST_CASE("switch look: review of NEXT2-222: the other player's weight on our plate is not our own press") {
    // coop_lift_ride's stander sets our OnState while the other stands on it, and a little longer.
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.look_only = true;
    s.On(1);
    s.Frames(5, true);
    CHECK(s.calls == Calls{"AS Button_Pushed on 2", "AS Lock_Locked on 1"});
    s.Shows(2, "Button_Wait");  // put back by its AI: down again
    s.Frames(40, true);
    CHECK(s.calls.size() == 3);
    s.calls.clear();
    s.Frames(20, false);
    CHECK(s.calls.empty());  // still stood on
    s.On(0);
    s.Frames(20, false);
    CHECK(s.calls == Calls{"AS Button_Wait on 2", "AS Lock_Wait on 1"});
    // Our own player's press: its AI shows it, and puts it up itself.
    Switch own("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    own.Slots({"Wait", "Lock_Locked", "Button_Pushed"});
    own.look_only = true;
    own.On(1);
    own.Frames(5, true);
    own.Frames(20, false);
    own.On(0);
    own.Shows(1, "Lock_Wait");
    own.Shows(2, "Button_Wait");
    own.Frames(20, false);
    CHECK(own.calls.empty());
}

TEST_CASE("switch look: review of NEXT2-222: pressed again before the let-go is played, it is still let go after") {
    Switch s("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    s.Slots({"Wait", "Lock_Wait", "Button_Wait"});
    s.look_only = true;
    s.Frames(5, true);
    s.Frames(2, false);
    s.Frames(5, true);
    CHECK(s.calls.size() == 2);
    s.Frames(30, false);
    CHECK(s.calls == Calls{"AS Button_Pushed on 2", "AS Lock_Locked on 1", "AS Button_Wait on 2", "AS Lock_Wait on 1"});
    Switch held("Obj_StepSwitch_A_02", {}, {"ForceOff"});
    held.Frames(3, true);
    held.Want(false);  // two walks with no frame of the game in between
    held.Want(true);
    held.Frames(3, true);
    held.Frames(20, false);
    CHECK(held.g.Get<std::uint8_t>(Switch::kBootUp) == 0);
    CHECK(held.calls == Calls{"ForceOff=1", "ForceOff=0"});
}

TEST_CASE("switch look: a value the AI does not have is given up with one line, a gone actor is forgotten") {
    Switch s("Obj_StepSwitch_A_01", {}, {"Other"});
    s.Frames(60, true);
    CHECK(s.calls.empty());
    const auto notes = s.looker.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("has no IsOn") != std::string::npos);
    Switch gone("Obj_StepSwitch_A_01", {}, {"IsOn"});
    gone.g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, 0);
    gone.Frames(3, true);
    CHECK(gone.calls.empty());
}

TEST_CASE("switch look: only an event played in front of us by a group presses its switch") {
    CoopSwitchLook::Events e;
    const auto walk = [&e](bool played, bool others) {
        e.Begin();
        const bool rose = e.Rose(0x10, "Event", played, others);
        e.End();
        return rose;
    };
    CHECK_FALSE(walk(false, true));
    CHECK(walk(true, true));
    CHECK(walk(true, false));  // it stays
    e.Begin();
    e.End();                          // the room went
    CHECK_FALSE(walk(true, true));    // loaded with the event played: the room's own load decides
    CoopSwitchLook::Events solo;
    solo.Begin();
    CHECK_FALSE(solo.Rose(0x10, "Event", false, false));
    CHECK_FALSE(solo.Rose(0x10, "Event", true, false));
}

TEST_CASE("switch look: which switches of the two tables are told") {
    // A new switch in either table must be thought about: these are the only ones left as they are.
    const auto left_out = [](std::string_view n) {
        return n.starts_with("Obj_SolarSwitch_") || n == "Obj_InsideJabu_Jabu_StepSwitch_A_04" ||
               n == "Obj_SwitchHit_A_04" || n == "Obj_SwitchHit_A_06";
    };
    for (const auto& s : CoopEyeSwitch::Switches()) {
        CAPTURE(std::string(s.actor));
        CHECK((CoopSwitchLook::KindOf(s.actor) == Kind::none) == left_out(s.actor));
    }
    for (const auto& s : CoopRoomObjects::SwitchPlugs()) {
        if (CoopRoomObjects::FireLine(s) || CoopRoomObjects::LightLine(s) || CoopRoomObjects::EyeLine(s)) {
            CHECK(CoopSwitchLook::KindOf(s.name) == Kind::none);
        } else {
            CAPTURE(std::string(s.name));
            CHECK((CoopSwitchLook::KindOf(s.name) == Kind::none) == left_out(s.name));
        }
    }
    CHECK(CoopSwitchLook::WaitsForAsker(Kind::hammer));
    CHECK_FALSE(CoopSwitchLook::WaitsForAsker(Kind::eye));
    CHECK_FALSE(CoopSwitchLook::ForEvent(Kind::timed_plate));
}
