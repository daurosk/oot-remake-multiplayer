// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for Barinade's arm cut before we came (lichii/hook/coop_arm_cut.cpp, NEXT2-215).
#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_arm_cut.h"
#include "coop_fairy.h"
#include "coop_logic_set.h"

namespace {

namespace a = CoopArmCut;

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kBoss = 0x100000;
constexpr std::uint64_t kArms = 0x200000;  // arm i at + i * 0x10000
constexpr std::uint64_t kEntries = 0x300000;
constexpr std::uint64_t kHeldActor = kMain + 0x1234;  // the entries' own "which actor"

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
    a::Cutter cutter;
    std::uint64_t now = 5000;
    int blocks = 0;
    bool named_slots = true;  // her AS has the slots Break_Tentacle_* (9, 10, 11)

    static std::uint64_t Arm(std::uint64_t i) { return kArms + i * 0x10000; }
    static std::uint64_t Bind(std::uint64_t i) { return Arm(i) + 0x3000; }

    World() {
        const std::uint64_t parts = kBoss + 0x1000, holder = kBoss + 0x2000, physics = kBoss + 0x3000;
        const std::uint64_t list = kBoss + 0x4000, part_rows = kBoss + 0x5000, rows = kBoss + 0x6000;
        const std::uint64_t items = kBoss + 0x7000, vtable = kBoss + 0x8000;
        Present(kBoss);
        g.Put(kBoss + a::addr::kActorComponents, parts);
        g.Put(parts + a::addr::kHolder, holder);
        g.Put(parts + a::addr::kAnimation, kBoss + 0x9000);
        g.Put(parts + a::addr::kPhysics, physics);
        g.Put(physics + a::addr::kPhysicsParts, list);
        g.Put(list + a::addr::kPartCount, std::int32_t{9});
        g.Put(list + a::addr::kPartRows, part_rows);
        for (std::uint32_t i = 0; i < 9; ++i) {
            g.Put(list + a::addr::kPartIndex + i, static_cast<std::uint8_t>(8 - i));
            g.Put(part_rows + 0x10 * (8 - i), i);
        }
        // A holder of 4 rows; another name sits in ours, so ours is in the one after it.
        const std::uint32_t at = a::kArmHolder % 4;
        g.Put(holder + a::addr::kHolderRows, rows);
        g.Put(holder + a::addr::kHolderSize, std::uint32_t{4});
        g.Put(rows + 0x20 * at, a::kArmHolder + 4);
        const std::uint64_t row = rows + 0x20 * ((at + 1) % 4);
        g.Put(row, a::kArmHolder);
        g.Put(row + a::addr::kRowCount, std::uint32_t{3});
        g.Put(row + a::addr::kRowEntries, items);
        g.Put(vtable + a::addr::kEntryActor, kHeldActor);
        for (std::uint64_t i = 0; i < 3; ++i) {
            g.Put(items + 8 * i, kEntries + i * 0x100);
            g.Put(kEntries + i * 0x100, vtable);
            Present(Arm(i));
            g.Put(Arm(i) + a::addr::kActorComponents, Arm(i) + 0x2000);
            g.Put(Arm(i) + 0x2000 + a::addr::kModelBind, Bind(i));
            g.Put(Bind(i) + a::addr::kBindActorBone, std::int32_t{-1});
            g.Put(Bind(i) + a::addr::kBindIdA, std::uint16_t{0xffff});
            g.Put(Bind(i) + a::addr::kBindIdB, std::uint16_t{0xffff});
            g.Put(Bind(i) + a::addr::kBindLink, std::uint64_t{0x77});
        }
    }
    void Present(std::uint64_t actor) {
        g.Put(actor + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
    }
    void Want(std::vector<a::Off> off, bool event = false) {
        cutter.Want(std::move(off), event, kMain, now);
    }
    // What her slot 9 + i plays, as the game's own controller holds it.
    void Shows(std::uint64_t i, const std::string& name) {
        constexpr std::uint64_t kSlots = 0x500000;
        std::uint64_t at = kBoss, next = kSlots;
        for (const std::uint64_t step : CoopPuppet::addr::kControllerPath) {
            if (const auto there = g.Get<std::uint64_t>(at + step); there != 0) {
                at = there;
            } else {
                g.Put(at + step, next);
                at = next;
                next += 0x1000;
            }
        }
        const std::uint64_t body = kSlots + 0x20000 + i * 0x1000, text = body + 0x800;
        g.Put(at + CoopPuppet::addr::kSlotCount, std::uint32_t{13});
        g.Put(at + CoopPuppet::addr::kSlots, kSlots + 0x10000);
        g.Put(kSlots + 0x10000 + 0x48 * (9 + i), body);
        g.Put(body + CoopPuppet::addr::kSlotName, text);
        g.Write(text, name.c_str(), name.size() + 1);
    }
    // Frames with the walk going on; the stumps played (their names' addresses in main).
    std::vector<std::uint64_t> Stumps(int frames, const std::vector<a::Off>& off, bool event) {
        std::vector<std::uint64_t> out;
        for (int f = 0; f < frames; ++f) {
            Want(off, event);
            for (const auto& c : Frame()) {
                if (c.function != kMain + CoopPuppet::addr::kPlayAs) continue;
                CHECK(g.Get<std::uint64_t>(c.x[0]) == kBoss);
                const auto name = g.Get<std::uint64_t>(c.x[0] + 8);
                out.push_back(name - kMain);
                for (std::uint32_t i = 0; i < 3; ++i) {
                    if (name != kMain + a::kItems[i].stump) continue;
                    CHECK(g.Get<std::int32_t>(c.x[0] + 0x10) == static_cast<std::int32_t>(9 + i));
                    if (takes) Shows(i, kStumps[i]);
                }
            }
        }
        return out;
    }
    static constexpr const char* kStumps[3] = {"Break_Tentacle_Back", "Break_Tentacle_Left", "Break_Tentacle_Right"};
    bool takes = true;  // the game takes the play
    void Unbind(std::uint64_t i) { g.Put(Bind(i) + a::addr::kBindLink, std::uint64_t{0}); }
    // A frame of the svc caller, the game's answers given; the calls that are not the block or "which actor".
    std::vector<CoopPuppet::Call> Frame() {
        now += 33;
        std::vector<CoopPuppet::Call> got;
        auto call = cutter.Step(g, false, 0, now);
        for (int i = 0; call && i < 20; ++i) {
            std::uint64_t result = 0;
            if (call->function == kMain + CoopLogicSet::addr::kMalloc) {
                ++blocks;
                result = kBlock;
                for (std::uint64_t at = 0; at < call->x[0]; ++at) g.Put(kBlock + at, std::uint8_t{0xff});  // not cleared
            } else if (call->function == kHeldActor) {
                CHECK(call->x[1] == kBoss);
                result = Arm((call->x[0] - kEntries) / 0x100);
            } else if (call->function == kMain + a::addr::kSlotOf) {
                CHECK(call->x[0] == kBoss);
                result = 0;
                for (std::uint32_t n = 0; n < 3 && named_slots; ++n) {
                    if (g.Get<std::uint64_t>(call->x[1]) == kMain + a::kItems[n].stump) result = 9 + n;
                }
            } else {
                got.push_back(*call);
                if (call->function == kMain + a::addr::kCut) Unbind(call->x[3]);
            }
            call = cutter.Step(g, true, result, now);
        }
        return got;
    }
};

}  // namespace

TEST_CASE("arm cut: each arm off before we came gets her own cut, its targets off and her upper arm hidden, once") {
    for (std::uint32_t i = 0; i < 3; ++i) {
        CAPTURE(i);
        World w;
        w.Want({{World::Arm(i), kBoss, 125.0f}});
        CHECK(w.Frame().empty());  // our block
        CHECK(w.blocks == 1);
        const auto calls = w.Frame();
        REQUIRE(calls.size() == 3);
        CHECK(calls[0].function == kMain + a::addr::kCut);
        CHECK(calls[0].x[0] == kBoss);
        CHECK(calls[0].x[1] == 0);
        CHECK(calls[0].x[2] == 4 + i);
        CHECK(calls[0].x[3] == i);
        CHECK(calls[1].function == kMain + a::addr::kTargets);
        const std::uint64_t node = calls[1].x[0];
        CHECK(w.g.Get<std::uint64_t>(w.g.Get<std::uint64_t>(w.g.Get<std::uint64_t>(node + 8) + 8) + 0x1f0) == kBoss);
        CHECK(w.g.Get<std::uint64_t>(calls[1].x[1]) == kMain + a::kItems[i].upper);
        CHECK(w.g.Get<std::uint64_t>(calls[1].x[2]) == kMain + a::kItems[i].target);
        CHECK(calls[1].x[3] == i);
        // NEXT2-223, NEXT303: her own model's upper arm, on the slot of its name, never on her body's (0).
        CHECK(calls[2].function == kMain + CoopPuppet::addr::kPlayAs);
        const std::uint64_t request = calls[2].x[0];
        CHECK(w.g.Get<std::uint64_t>(request) == kBoss);
        CHECK(w.g.Get<std::uint64_t>(request + 8) == kMain + a::kItems[i].stump);
        CHECK(w.g.Get<std::int32_t>(request + 0x10) == static_cast<std::int32_t>(9 + i));
        CHECK(w.g.Get<float>(request + 0x14) == 1.0f);
        CHECK(w.g.Get<float>(request + 0x18) == -1.0f);
        CHECK(w.g.Get<float>(request + 0x1c) == -1.0f);
        CHECK(w.g.Get<std::uint64_t>(request + 0x20) == 0);
        CHECK(w.g.Get<std::uint64_t>(request + 0x28) == 0);
        CHECK(w.Frame().empty());
    }
}

TEST_CASE("arm cut: an arm off already, or cut just now, is left to her own cut") {
    World w;
    w.Unbind(0);
    w.Want({{World::Arm(0), kBoss, 125.0f}, {World::Arm(1), kBoss, 2.0f}});
    for (int i = 0; i < 20; ++i) CHECK(w.Frame().empty());
    w.Unbind(1);  // the owner's cut verb ran here
    w.Want({{World::Arm(0), kBoss, 125.0f}, {World::Arm(1), kBoss, 40.0f}});
    CHECK(w.Frame().empty());
    CHECK(w.blocks == 0);
}

TEST_CASE("arm cut: two arms off for a returner (NEXT2-223), one cut while we are there that the verb left bound (NEXT303)") {
    World w;
    w.Want({{World::Arm(0), kBoss, 126.2f}, {World::Arm(2), kBoss, 127.0f}});
    std::vector<std::uint64_t> shown;
    for (int i = 0; i < 6; ++i) {
        for (const auto& c : w.Frame()) {
            if (c.function == kMain + CoopPuppet::addr::kPlayAs) shown.push_back(w.g.Get<std::uint64_t>(c.x[0] + 8));
        }
    }
    CHECK(shown == std::vector<std::uint64_t>{kMain + a::kItems[0].stump, kMain + a::kItems[2].stump});

    World first;  // the owner's verb ran here, named no arm and cut nothing: ours does, at the owner's frame 4.3
    first.Want({{World::Arm(0), kBoss, 0.4f}});
    CHECK(first.Frame().empty());
    CHECK(first.blocks == 0);
    first.Want({{World::Arm(0), kBoss, 4.3f}});
    CHECK(first.Frame().empty());  // our block
    CHECK(first.Frame().size() == 3);
}

TEST_CASE("arm cut: no slot of that name on her, nothing is played on her body's slot") {
    World w;
    w.named_slots = false;
    w.Want({{World::Arm(0), kBoss, 125.0f}});
    CHECK(w.Frame().empty());
    CHECK(w.Frame().size() == 2);  // the cut and the targets
}

TEST_CASE("arm cut: nothing while she is not loaded, her part is missing or the walk stopped") {
    World w;
    w.g.Put(kBoss + CoopFairy::addr::kActorState, std::uint32_t{0});
    w.Want({{World::Arm(2), kBoss, 125.0f}});
    CHECK(w.Frame().empty());
    CHECK(w.blocks == 0);
    w.Present(kBoss);
    w.now += a::kStaleMs + 1;
    CHECK(w.Frame().empty());
    CHECK(w.blocks == 0);
    w.Want({{World::Arm(2), kBoss, 125.0f}});
    w.g.Put(kBoss + 0x4000 + a::addr::kPartCount, std::int32_t{0});
    CHECK(w.Frame().empty());
    CHECK(w.Frame().empty());
    CHECK(w.blocks == 1);
}

TEST_CASE("arm cut: a returner's intro shows the upper arm again, it is hidden again after it (NEXT2-353)") {
    const std::vector<a::Off> off{{World::Arm(0), kBoss, 127.0f}, {World::Arm(1), kBoss, 126.0f}, {World::Arm(2), kBoss, 126.0f}};
    const std::vector<std::uint64_t> all{a::kItems[0].stump, a::kItems[1].stump, a::kItems[2].stump};
    const std::string back = "NotBreak_Tentacle_";
    World w;
    CHECK(w.Stumps(10, off, false) == all);
    CHECK(w.Stumps(60, off, false).empty());  // they stay
    // Her intro: its own moves are left alone, and the owner's plays do not reach us while it runs.
    for (int i = 0; i < 3; ++i) w.Shows(i, "C02-Enemy_DungeonBoss_Barinade-A-0");
    CHECK(w.Stumps(60, {}, true).empty());
    SUBCASE("to its end: NotBreak just before the event is over") {
        w.Shows(0, back + "Back");
        w.Shows(1, back + "Left");
        w.Shows(2, back + "Right");
        CHECK(w.Stumps(5, {}, true).size() == 3);
        CHECK(w.Stumps(100, off, false).empty());
    }
    SUBCASE("skipped or cut short: its move is left there") {
        CHECK(w.Stumps(5, off, false).size() == 3);
        CHECK(w.Stumps(100, off, false).empty());
    }
    SUBCASE("the owner is gone by then: the arm is still off here") {
        w.Shows(1, back + "Left");
        CHECK(w.Stumps(5, {}, true) == std::vector<std::uint64_t>{a::kItems[1].stump});
    }
    SUBCASE("the game does not take it: asked a few times, not for ever") {
        w.takes = false;
        w.Shows(0, back + "Back");
        CHECK(w.Stumps(2000, off, true).size() == a::kAgainMost);
    }
}

TEST_CASE("arm cut: the arm is not forgotten when the walk stops: a held game, a hitch, the session's end, a reconnect") {
    World w;
    CHECK(w.Stumps(40, {{World::Arm(0), kBoss, 127.0f}}, true).size() == 1);
    w.Shows(0, "C07-Enemy_DungeonBoss_Barinade-A-0");
    w.now += 3000;  // no presents, no game frames
    for (int i = 0; i < 100; ++i) CHECK(w.Frame().empty());  // frames without a walk: the intro's move is left alone
    SUBCASE("no walk again: the session is over") {}
    SUBCASE("a new session's first walk knows no arms yet") {
        w.Want({}, true);
        CHECK(w.Frame().empty());
    }
    w.Shows(0, "NotBreak_Tentacle_Back");
    REQUIRE(w.Frame().size() == 1);
    w.Shows(0, World::kStumps[0]);
    for (int i = 0; i < 100; ++i) CHECK(w.Frame().empty());
}

TEST_CASE("arm cut: only an arm cut here is hidden again, and not a new Barinade's") {
    const std::vector<a::Off> off{{World::Arm(0), kBoss, 127.0f}};
    World w;
    CHECK(w.Stumps(40, off, false).size() == 1);
    w.Shows(1, "NotBreak_Tentacle_Left");  // an arm that still hangs
    CHECK(w.Stumps(40, off, false).empty());
    SUBCASE("a load, or the title") {
        w.cutter.Forget();
    }
    SUBCASE("her room was left: the game took the arm away, another is made there") {
        w.g.Put(World::Arm(0) + CoopFairy::addr::kActorState, std::uint32_t{0});
        CHECK(w.Frame().empty());
        w.Present(World::Arm(0));
    }
    SUBCASE("the arm holds to her again") {
        w.g.Put(World::Bind(0) + a::addr::kBindLink, std::uint64_t{0x77});
        w.Want({}, false);
        CHECK(w.Frame().empty());
    }
    w.Shows(0, "NotBreak_Tentacle_Back");
    CHECK(w.Stumps(100, {}, false).empty());
}

TEST_CASE("part items: each arm is its holder's item, asked until the holder is filled, then never again (NEXT2-342)") {
    World w;
    a::Namer namer;
    int asked = 0;
    bool filled = false;
    const std::vector<a::Part> parts{{World::Arm(0), a::kArm}, {World::Arm(1), a::kArm}, {World::Arm(2), a::kArm}};
    const auto frame = [&] {
        w.now += 33;
        auto call = namer.Step(w.g, false, 0, w.now);
        for (int i = 0; call && i < 20; ++i) {
            ++asked;
            CHECK(call->function == kHeldActor);
            CHECK(call->x[1] == kBoss);
            const std::uint64_t item = (call->x[0] - kEntries) / 0x100;
            // The game made them in another order: item 0 holds the last actor of the walk.
            call = namer.Step(w.g, true, filled ? World::Arm(2 - item) : 0, w.now);
        }
    };
    CHECK(namer.Want(parts, {kBoss}, w.now).empty());
    frame();
    CHECK(asked == 3);
    CHECK(namer.Want(parts, {kBoss}, w.now).empty());  // empty places name nobody
    filled = true;
    frame();
    const auto items = namer.Want(parts, {kBoss}, w.now);
    REQUIRE(items.size() == 3);
    for (std::uint32_t i = 0; i < 3; ++i) {
        CHECK(items.at(World::Arm(i)).item == 2 - i);
        CHECK(items.at(World::Arm(i)).holder == a::kArmHolder);
        CHECK(items.at(World::Arm(i)).boss == kBoss);
    }
    asked = 0;
    frame();
    CHECK(asked == 0);
    // Off the walk (a scene change): forgotten, so an actor made at the same address is asked anew.
    CHECK(namer.Want({}, {}, w.now).empty());
    CHECK(namer.Want(parts, {kBoss}, w.now).empty());
    // No walk any more (a load): nothing is asked.
    w.now += a::kStaleMs + 100;
    frame();
    CHECK(asked == 0);
}
