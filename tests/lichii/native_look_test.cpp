// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 looks: the real Player takes its player's puppet's textures (lichii/hook/coop_native_look.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <vector>

#include "../../lichii/hook/coop_native_look.h"

using namespace CoopNativeLook;
namespace CC = CoopCharColours;

namespace {

// A guest: bytes by address, actors made with a bump allocator. Calls: a unit's material count, and kSetTexture
// doing what main+0x34A5910 does (stores {texture, slot} in the object's live lists at +0x50 / +0x58).
struct Guest {
    static constexpr std::uint64_t kMain = 0x80000000, kFnCount = kMain + 0xF10, kCell = 0x7000000;
    std::map<std::uint64_t, std::uint8_t> mem;
    std::uint64_t next = 0x100000;
    std::size_t set_calls = 0, count_calls = 0;
    std::map<std::uint64_t, std::int32_t> counts;   // unit -> materials

    std::uint64_t Alloc(std::uint64_t n) {
        const std::uint64_t a = next;
        next += (n + 0xFFF) & ~0xFFFull;
        return a;
    }
    void W64(std::uint64_t a, std::uint64_t v) {
        for (int i = 0; i < 8; i++) mem[a + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    void W32(std::uint64_t a, std::uint32_t v) {
        for (int i = 0; i < 4; i++) mem[a + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    std::uint64_t R64(std::uint64_t a) const {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; i++) {
            auto it = mem.find(a + i);
            v |= static_cast<std::uint64_t>(it == mem.end() ? 0 : it->second) << (8 * i);
        }
        return v;
    }

    // A model: per unit, per material its sampler count; textures named by `tex_base` + 0x100 unit + 0x10 mat + p.
    struct Made {
        std::uint64_t actor = 0;
        std::vector<std::vector<std::uint64_t>> objects;   // [unit][material]
    };
    Made Model(const std::vector<std::vector<std::uint8_t>>& units, std::uint64_t tex_base, std::uint64_t actor = 0) {
        Made m;
        m.actor = actor != 0 ? actor : Alloc(0x1000);
        const std::uint64_t comps = Alloc(0x1000), component = Alloc(0x100), model = Alloc(0x100),
                            list = Alloc(0x1000);
        W64(m.actor + CC::kActorComponents, comps);
        W64(comps + 8, component);
        W64(component + 0x18, model);
        W32(model + 0x20, static_cast<std::uint32_t>(units.size()));
        W64(model + 0x28, list);
        for (std::size_t u = 0; u < units.size(); u++) {
            const std::uint64_t ptr = Alloc(0x10), unit = Alloc(0x200), vt = Alloc(0x200),
                                objs = Alloc(0x80 * units[u].size() + 0x80);
            W64(list + 8 * u, ptr);
            W64(ptr, unit);
            W64(unit, vt);
            W64(vt + CC::kUnitMaterialCount, kFnCount);
            W64(unit + 0x108, objs);
            counts[unit] = static_cast<std::int32_t>(units[u].size());
            m.objects.emplace_back();
            for (std::size_t i = 0; i < units[u].size(); i++) {
                const std::uint64_t obj = objs + 0x80 * i, res = Alloc(0x100), live = Alloc(0x100),
                                    slots = Alloc(0x100);
                W64(obj, res);
                mem[res + kResSamplers] = units[u][i];
                mem[res + kResTextures] = static_cast<std::uint8_t>(units[u][i] + 2);   // (a palette past them)
                W64(obj + kObjTextures, live);
                W64(obj + kObjSlots, slots);
                for (std::uint8_t p = 0; p < units[u][i] + 2; p++) {
                    W64(live + 8u * p, tex_base + 0x100 * u + 0x10 * i + p);
                    W64(slots + 8u * p, (tex_base + 0x100 * u + 0x10 * i + p) ^ 0x5000);
                }
                m.objects.back().push_back(obj);
            }
        }
        return m;
    }
    std::uint64_t Bound(std::uint64_t obj, std::uint8_t p) const { return R64(R64(obj + kObjTextures) + 8u * p); }
    std::uint64_t BoundSlot(std::uint64_t obj, std::uint8_t p) const { return R64(R64(obj + kObjSlots) + 8u * p); }

    // Worn gear: handle k wears `piece` (CoopCharColours' walk: equipment +0x20 + 0x18 k, id at +0x10, link +8).
    void Wear(std::uint64_t actor, std::uint32_t k, std::uint64_t piece, std::uint32_t id) {
        const std::uint64_t comps = R64(actor + CC::kActorComponents);
        std::uint64_t equipment = R64(comps + CC::kActorEquipment);
        if (equipment == 0) {
            equipment = Alloc(0x1000);
            W64(comps + CC::kActorEquipment, equipment);
            for (std::uint32_t h = 0; h < CC::kGearCount; h++) {
                W32(equipment + CC::kGearFirst + CC::kGearStride * h + 0x10, 0xFFFFFFFFu);
            }
        }
        const std::uint64_t handle = equipment + CC::kGearFirst + CC::kGearStride * k, link = Alloc(0x100);
        W32(handle + 0x10, id);
        W64(handle + 8, link);
        W32(link + 0x48, id);
        W64(link + 0x40, piece);
        W32(piece + 0x2c, 3);   // (present)
        W32(piece + CC::kActorFlags, CC::kShownBit);
    }

    CC::Game Game() {
        CC::Game g;
        g.main_base = kMain;
        g.read = [this](std::uint64_t a, void* out, std::size_t n) {
            for (std::size_t i = 0; i < n; i++) {
                auto it = mem.find(a + i);
                static_cast<std::uint8_t*>(out)[i] = it == mem.end() ? 0 : it->second;
            }
            return true;
        };
        g.write = [this](std::uint64_t a, const void* in, std::size_t n) {
            for (std::size_t i = 0; i < n; i++) mem[a + i] = static_cast<const std::uint8_t*>(in)[i];
            return true;
        };
        g.call = [this](std::uint64_t f, const std::array<std::uint64_t, 8>& x) -> std::optional<std::uint64_t> {
            if (f == kFnCount) {
                count_calls++;
                return static_cast<std::uint64_t>(counts[x[0]]);
            }
            if (f == kMain + kSetTexture) {
                set_calls++;
                const auto p = static_cast<std::uint32_t>(x[1]);
                W64(R64(x[0] + kObjTextures) + 8u * p, R64(x[2]));
                W64(R64(x[0] + kObjSlots) + 8u * p, R64(x[2] + 8));
                return 0;
            }
            return std::nullopt;
        };
        return g;
    }
};

const std::vector<std::vector<std::uint8_t>> kBody = {{3, 2}, {4}, {1, 1, 2}};

}  // namespace

TEST_CASE("native look: the real Player gets every drawn texture of its player's puppet, the palette left alone") {
    Guest g;
    const auto donor = g.Model(kBody, 0xD0000000), target = g.Model(kBody, 0xE0000000);
    State s;
    s.cell = Guest::kCell;
    const auto game = g.Game();
    const Result r = Copy(game, s, donor.actor, target.actor, 1000);
    CHECK(r.Matches());
    CHECK(r.set == 3 + 2 + 4 + 1 + 1 + 2);
    CHECK(g.count_calls == 6);   // (each unit of both models, once)
    for (std::size_t u = 0; u < kBody.size(); u++) {
        for (std::size_t m = 0; m < kBody[u].size(); m++) {
            for (std::uint8_t p = 0; p < kBody[u][m]; p++) {
                CHECK(g.Bound(target.objects[u][m], p) == g.Bound(donor.objects[u][m], p));
                CHECK(g.BoundSlot(target.objects[u][m], p) == g.BoundSlot(donor.objects[u][m], p));
            }
            // the palette entries past the samplers stay the target's own
            CHECK(g.Bound(target.objects[u][m], kBody[u][m]) == 0xE0000000 + 0x100 * u + 0x10 * m + kBody[u][m]);
        }
    }
    // the donor is never written
    CHECK(g.Bound(donor.objects[0][0], 0) == 0xD0000000);

    SUBCASE("next frame: all the same, reads only (no call)") {
        const std::size_t before = g.set_calls + g.count_calls;
        const Result again = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(again.Matches());
        CHECK(again.set == 0);
        CHECK(again.same == 13);
        CHECK(g.set_calls + g.count_calls == before);
    }
    SUBCASE("a set is due but the unit has fewer materials now, or its object is freed: none is made") {
        g.W64(g.R64(target.objects[1][0] + kObjTextures) + 8 * 2, 0x1234);
        const std::size_t before = g.set_calls;
        SUBCASE("the object's own function is a heap address") {
            g.W64(target.objects[1][0] + CoopCharColours::kObjTextureCall, 0x10564f4c68);
            CHECK(Copy(game, s, donor.actor, target.actor, 1000).cut);
        }
        SUBCASE("the count changed") {
            for (auto& c : g.counts) c.second -= 1;
            CHECK(Copy(game, s, donor.actor, target.actor, 1000).cut);
        }
        SUBCASE("the donor is being deleted") {
            g.W64(donor.actor + CoopCharColours::kActorStateAt, 9);
            CHECK(Copy(game, s, donor.actor, target.actor, 1000).cut);
        }
        CHECK(g.set_calls == before);
    }
    SUBCASE("the game binds its own texture again (a tunic change): put back on the next frame") {
        g.W64(g.R64(target.objects[1][0] + kObjTextures) + 8 * 2, 0x1234);
        const Result again = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(again.set == 1);
        CHECK(g.Bound(target.objects[1][0], 2) == g.Bound(donor.objects[1][0], 2));
    }
    SUBCASE("another donor (the player's colour changed: a new puppet): every place again") {
        const auto other = g.Model(kBody, 0xC0000000);
        const Result again = Copy(game, s, other.actor, target.actor, 1000);
        CHECK(again.set == 13);
        CHECK(g.Bound(target.objects[2][2], 1) == 0xC0000000 + 0x200 + 0x20 + 1);
    }
}

TEST_CASE("native look: a model of another layout is a body mismatch and nothing is written") {
    Guest g;
    const auto game = g.Game();
    State s;
    s.cell = Guest::kCell;
    SUBCASE("unit count") {
        const auto donor = g.Model({{3, 2}, {4}}, 0xD0000000), target = g.Model(kBody, 0xE0000000);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.body_mismatch);
        CHECK_FALSE(r.Matches());
        CHECK(r.why.find("3 model unit(s), the puppet's 2") != std::string::npos);
        CHECK(g.set_calls == 0);
    }
    SUBCASE("material count") {
        const auto donor = g.Model({{3, 2}, {4, 1}, {1, 1, 2}}, 0xD0000000), target = g.Model(kBody, 0xE0000000);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.body_mismatch);
        CHECK(r.why.find("unit 1 has 1 material(s), the puppet's 2") != std::string::npos);
    }
    SUBCASE("sampler count (Snail's model against the game's copy)") {
        const auto donor = g.Model({{3, 2}, {4}, {1, 2, 2}}, 0xD0000000), target = g.Model(kBody, 0xE0000000);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.body_mismatch);
        CHECK(r.why.find("unit 2 material 1 samples 1") != std::string::npos);
    }
}

TEST_CASE("native look: no model yet, no cell, or a budget: it waits, fails or goes on next frame") {
    Guest g;
    const auto game = g.Game();
    const auto donor = g.Model(kBody, 0xD0000000), target = g.Model(kBody, 0xE0000000);
    State s;
    SUBCASE("no cell") {
        CHECK(Copy(game, s, donor.actor, target.actor).failed);
        CHECK(g.set_calls == 0);
    }
    s.cell = Guest::kCell;
    SUBCASE("the target's model not made yet") {
        const std::uint64_t bare = g.Alloc(0x1000);
        const Result r = Copy(game, s, donor.actor, bare, 1000);
        CHECK(r.waiting);
        CHECK_FALSE(r.Matches());
        CHECK(g.set_calls == 0);
    }
    SUBCASE("a puppet texture not bound yet: the rest is done, waiting") {
        g.W64(g.R64(donor.objects[0][1] + kObjTextures) + 8, 0);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.waiting);
        CHECK(r.set == 12);
    }
    SUBCASE("budget of 5 calls: cut, then finished over the next frames") {
        Result r = Copy(game, s, donor.actor, target.actor, 5);
        CHECK(r.cut);
        std::size_t set = r.set;
        for (int i = 0; i < 10 && !r.Matches(); i++) {
            r = Copy(game, s, donor.actor, target.actor, 5);
            set += r.set;
        }
        CHECK(r.Matches());
        CHECK(set == 13);
    }
}

TEST_CASE("native look: gear pieces by handle, another item or one side only is a gear mismatch") {
    Guest g;
    const auto game = g.Game();
    const auto donor = g.Model(kBody, 0xD0000000), target = g.Model(kBody, 0xE0000000);
    const auto sword_d = g.Model({{2}}, 0xD1000000), sword_t = g.Model({{2}}, 0xE1000000);
    g.Wear(donor.actor, 0, sword_d.actor, 7);
    g.Wear(target.actor, 0, sword_t.actor, 9);
    State s;
    s.cell = Guest::kCell;
    SUBCASE("the same item: its textures too") {
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.Matches());
        CHECK(r.set == 13 + 2);
        CHECK(g.Bound(sword_t.objects[0][0], 1) == 0xD1000001);
        CHECK(s.pieces.size() == 1);
    }
    SUBCASE("another item (other layout) on the same handle") {
        const auto shield_d = g.Model({{3}, {1}}, 0xD2000000), shield_t = g.Model({{2}}, 0xE2000000);
        g.Wear(donor.actor, 2, shield_d.actor, 11);
        g.Wear(target.actor, 2, shield_t.actor, 12);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.gear_mismatch);
        CHECK_FALSE(r.body_mismatch);
        CHECK(r.why.find("gear handle 2") != std::string::npos);
        CHECK(r.undressed == 1u << 2);   // (design-look-mismatch: only that piece)
        CHECK(g.Bound(sword_t.objects[0][0], 0) == 0xD1000000);   // the sword is still done
    }
    SUBCASE("worn by the puppet only (their shield, none in your save)") {
        const auto shield_d = g.Model({{3}}, 0xD2000000);
        g.Wear(donor.actor, 3, shield_d.actor, 11);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.gear_mismatch);
        CHECK(r.why == "gear handle 3: worn by the puppet, not the real Player");
        CHECK(r.undressed == 1u << 3);
        CHECK(g.Bound(sword_t.objects[0][0], 0) == 0xD1000000);   // the sword is still done
    }
    SUBCASE("a piece one side kept at a handle their player wears nothing in now is no mismatch (owner rc0130)") {
        // The held slingshot (handle 3) stays put away on the real Player after its player emptied the slot; the
        // donor's fresh copy after a lift was made without it. And the other way round (handle 5 on the donor only).
        const auto sling_t = g.Model({{3}}, 0xE2000000), tool_d = g.Model({{3}}, 0xD2000000);
        g.Wear(target.actor, 3, sling_t.actor, 12);
        g.Wear(donor.actor, 5, tool_d.actor, 13);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000, (1u << 3) | (1u << 5));
        CHECK_FALSE(r.gear_mismatch);
        CHECK(r.Matches());
        CHECK(s.pieces.size() == 1);   // (the sword, worn by both)
        // Their player takes an item there again (no longer idle): one side only is a mismatch as before.
        const Result r2 = Copy(game, s, donor.actor, target.actor, 1000, 1u << 5);
        CHECK(r2.gear_mismatch);
        CHECK(r2.why == "gear handle 3: worn by the real Player, not the puppet");
    }
    SUBCASE("worn by the real Player only") {
        const auto shield_t = g.Model({{3}}, 0xE2000000);
        g.Wear(target.actor, 4, shield_t.actor, 12);
        const Result r = Copy(game, s, donor.actor, target.actor, 1000);
        CHECK(r.gear_mismatch);
        CHECK(r.why == "gear handle 4: worn by the real Player, not the puppet");
        CHECK(r.undressed == 1u << 4);
    }
}

TEST_CASE("native look dresser: a gear difference never refuses the real Player (design-look-mismatch)") {
    // Owner rc0130 (A 16767): our own held-item change emptied their real Player's held slot (handle 3) while the
    // donor kept the slingshot; 3 s later the real Player was dropped: no Lifter, no lift of that player.
    Guest g;
    const auto game = g.Game();
    const auto donor = g.Model(kBody, 0xD0000000), target = g.Model(kBody, 0xE0000000);
    const auto sling_d = g.Model({{3}}, 0xD2000000), sling_t = g.Model({{3}}, 0xE2000000);
    g.Wear(donor.actor, 3, sling_d.actor, 11);
    std::vector<std::uint8_t> refused;
    std::vector<std::string> said;
    const Dresser::Fail fail = [&](std::uint8_t n, std::uint64_t, const std::string&, bool) { refused.push_back(n); };
    const Dresser::Say say = [&](const std::string& line) { said.push_back(line); };
    const auto count = [&](const char* text) {
        return std::count_if(said.begin(), said.end(),
                             [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    Dresser d;
    const std::vector<Wearer> w = {{.number = 2, .actor = target.actor, .donor = donor.actor, .cell = Guest::kCell,
                                    .donor_name = "CoopPuppet_Child_Red", .look_key = 5, .idle_handles = 0}};
    SUBCASE("from the start: dressed after kMismatchMs with that piece left as it is") {
        std::uint64_t now = 1000;
        for (; now < 1000 + Dresser::kMismatchMs; now += 100) d.Frame(game, w, now, fail, say);
        CHECK(d.Dressed(2) == 0);   // (a donor may still be putting its gear on)
        CHECK(d.Undressed(2) == 0);
        for (; now < 1000 + 3 * Dresser::kMismatchMs; now += 100) d.Frame(game, w, now, fail, say);
        CHECK(refused.empty());
        CHECK(d.Dressed(2) == target.actor);
        CHECK(d.Undressed(2) == 1u << 3);
        CHECK(g.Bound(target.objects[2][2], 1) == g.Bound(donor.objects[2][2], 1));   // the body wears their look
        CHECK(count("gear handle 3: worn by the puppet, not the real Player: that piece is left as it is") == 1);
    }
    SUBCASE("after it matched: stays dressed, the handle is told after kMismatchMs, and matches again") {
        g.Wear(target.actor, 3, sling_t.actor, 12);
        d.Frame(game, w, 1000, fail, say);
        REQUIRE(d.Dressed(2) == target.actor);
        g.Wear(target.actor, 3, 0, 0xFFFFFFFFu);   // the game takes it off (our own item switch)
        d.Frame(game, w, 1100, fail, say);
        CHECK(d.Dressed(2) == target.actor);
        CHECK(d.Undressed(2) == 0);   // (a piece being made again: not yet)
        std::uint64_t now = 1200;
        for (; now < 1200 + 2 * Dresser::kMismatchMs; now += 100) d.Frame(game, w, now, fail, say);
        CHECK(refused.empty());
        CHECK(d.Dressed(2) == target.actor);
        CHECK(d.Undressed(2) == 1u << 3);
        g.Wear(target.actor, 3, sling_t.actor, 12);   // worn again (Director::Undressed)
        d.Frame(game, w, now, fail, say);
        CHECK(d.Undressed(2) == 0);
        CHECK(count("P2 gear matches again") == 1);
        CHECK(g.Bound(sling_t.objects[0][0], 2) == 0xD2000002);
    }
}

TEST_CASE("native look dresser: each real Player takes its donor's look, a lasting mismatch refuses that player only") {
    Guest g;
    const auto game = g.Game();
    const auto donor1 = g.Model(kBody, 0xD0000000), target1 = g.Model(kBody, 0xE0000000);
    const auto donor2 = g.Model(kBody, 0xC0000000), target2 = g.Model({{3, 2}, {4}}, 0xB0000000);   // another layout
    std::vector<std::pair<int, std::uint64_t>> refused;
    std::vector<std::string> said;
    std::vector<bool> transient;
    const Dresser::Fail fail = [&](std::uint8_t n, std::uint64_t key, const std::string&, bool t) {
        refused.emplace_back(n, key);
        transient.push_back(t);
    };
    const Dresser::Say say = [&](const std::string& line) { said.push_back(line); };
    Dresser d;
    std::vector<Wearer> w = {{.number = 1, .actor = target1.actor, .donor = donor1.actor, .cell = Guest::kCell,
                              .donor_name = "CoopPuppet_Child_Red", .look_key = 11, .idle_handles = 0},
                             {.number = 2, .actor = target2.actor, .donor = donor2.actor, .cell = Guest::kCell + 0x100,
                              .donor_name = "CoopPuppet_Child_Blue", .look_key = 22, .idle_handles = 0}};
    std::uint64_t now = 1000;
    for (; now < 1000 + Dresser::kMismatchMs - 100; now += 100) d.Frame(game, w, now, fail, say);
    CHECK(g.Bound(target1.objects[2][2], 1) == g.Bound(donor1.objects[2][2], 1));   // player 1 wears it
    CHECK(refused.empty());                                                         // player 2 not yet
    for (; now < 1000 + Dresser::kMismatchMs + 200; now += 100) d.Frame(game, w, now, fail, say);
    REQUIRE(refused.size() == 1);
    CHECK(refused[0] == std::pair<int, std::uint64_t>{2, 22});
    CHECK(transient == std::vector<bool>{false});   // a mismatch: kept for the look (not tried again on a scene load)
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& l) {
              return l.find("P1 wears its player's look (CoopPuppet_Child_Red, 13 textures") != std::string::npos;
          }) == 1);   // said once
    for (int i = 0; i < 5; ++i, now += 100) d.Frame(game, w, now, fail, say);
    CHECK(refused.size() == 1);   // refused once
    SUBCASE("player 1's game binds its own texture again: put back") {
        g.W64(g.R64(target1.objects[0][1] + kObjTextures) + 8, 0x1234);
        d.Frame(game, w, now, fail, say);
        CHECK(g.Bound(target1.objects[0][1], 1) == g.Bound(donor1.objects[0][1], 1));
    }
}

TEST_CASE("native look dresser: no donor made, or a mismatch that goes (gear still being put on)") {
    Guest g;
    const auto game = g.Game();
    const auto donor = g.Model(kBody, 0xD0000000), target = g.Model(kBody, 0xE0000000);
    std::vector<std::uint8_t> refused;
    std::vector<bool> transient;
    const Dresser::Fail fail = [&](std::uint8_t n, std::uint64_t, const std::string&, bool t) {
        refused.push_back(n);
        transient.push_back(t);
    };
    Dresser d;
    SUBCASE("no donor in kWaitMs: refused") {
        std::vector<Wearer> w = {{.number = 3, .actor = target.actor, .donor = 0, .cell = Guest::kCell,
                                  .donor_name = "CoopPuppet_Adult_C002", .look_key = 5, .idle_handles = 0}};
        d.Frame(game, w, 0, fail, nullptr);
        d.Frame(game, w, Dresser::kWaitMs - 1, fail, nullptr);
        CHECK(refused.empty());
        d.Frame(game, w, Dresser::kWaitMs, fail, nullptr);
        CHECK(refused == std::vector<std::uint8_t>{3});
        CHECK(transient == std::vector<bool>{true});   // a wait: tried again after the next scene load
        SUBCASE("a new real Player (made again): starts anew") {
            w[0].actor = donor.actor + 0x10;   // (another actor)
            d.Frame(game, w, Dresser::kWaitMs + 100, fail, nullptr);
            CHECK(refused.size() == 1);
        }
    }
    SUBCASE("the donor waits for room in the effect heap: not refused, the clock starts when it can be made") {
        std::vector<Wearer> w = {{.number = 3, .actor = target.actor, .donor = 0, .cell = Guest::kCell,
                                  .donor_name = "CoopPuppet_Adult_C002", .look_key = 5, .idle_handles = 0, .room_wait = true}};
        std::uint64_t now = 0;
        for (; now <= 4 * Dresser::kWaitMs; now += 1000) d.Frame(game, w, now, fail, nullptr);
        CHECK(refused.empty());
        w[0].room_wait = false;
        d.Frame(game, w, now, fail, nullptr);
        CHECK(refused.empty());
        d.Frame(game, w, now + Dresser::kWaitMs, fail, nullptr);
        CHECK(refused == std::vector<std::uint8_t>{3});
    }
    SUBCASE("the donor's shield comes a second later: no refusal") {
        const auto shield_d = g.Model({{3}}, 0xD2000000), shield_t = g.Model({{3}}, 0xE2000000);
        g.Wear(target.actor, 3, shield_t.actor, 12);
        std::vector<Wearer> w = {{.number = 1, .actor = target.actor, .donor = donor.actor, .cell = Guest::kCell,
                                  .donor_name = "CoopPuppet_Child", .look_key = 5, .idle_handles = 0}};
        d.Frame(game, w, 0, fail, nullptr);
        d.Frame(game, w, 1000, fail, nullptr);
        g.Wear(donor.actor, 3, shield_d.actor, 11);
        d.Frame(game, w, 1100, fail, nullptr);
        d.Frame(game, w, 1000 + Dresser::kMismatchMs + 100, fail, nullptr);
        CHECK(refused.empty());
        CHECK(g.Bound(shield_t.objects[0][0], 2) == 0xD2000002);
    }
    SUBCASE("no wearers: nothing read or called") {
        CHECK(d.Frame(game, {}, 0, fail, nullptr) == 0);
        CHECK(g.set_calls + g.count_calls == 0);
    }
}
