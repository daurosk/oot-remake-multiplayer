// SPDX-License-Identifier: GPL-3.0-or-later
// design-child-ids-0142 phase 0: the holder table and the child probe's path search (coop_child_probe.h).

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_child_probe.h"

namespace {

// A fake guest memory: u64 words by address; a read fails where nothing was written.
struct Fake {
    std::map<std::uint64_t, std::uint64_t> words;
    void Put(std::uint64_t at, std::uint64_t v) { words[at] = v; }
    bool operator()(std::uint64_t at, void* out, std::size_t size) const {
        auto it = words.lower_bound(at & ~std::uint64_t{7});
        if (it == words.end() || it->first >= at + size) return false;  // an unmapped block
        std::memset(out, 0, size);
        auto* bytes = static_cast<unsigned char*>(out);
        for (; it != words.end() && it->first < at + size; ++it) {
            for (std::uint64_t i = 0; i < 8; ++i) {  // (a read may be a part of a word)
                const std::uint64_t byte = it->first + i;
                if (byte >= at && byte < at + size) bytes[byte - at] = static_cast<unsigned char>(it->second >> (i * 8));
            }
        }
        return true;
    }
};

}  // namespace

TEST_CASE("child probe: the holder table is the romfs list") {
    const auto makers = CoopChildProbe::MakersOf("Enemy_Floormaster_Little");
    CHECK(makers.size() == 1);
    CHECK((makers[0]->maker == "Enemy_Floormaster" && makers[0]->holder == "Little"));
    CHECK((makers[0]->max == 3 && makers[0]->recreate && makers[0]->hash == 0xabf86a0du));
    CHECK(CoopChildProbe::MakersOf("Enemy_Gohma_Larva").size() == 2);  // both eggs hold it
    CHECK(CoopChildProbe::IsMaker("Enemy_Leever_Big"));
    CHECK(!CoopChildProbe::IsMaker("Enemy_Leever"));
    CHECK(CoopChildProbe::MakersOf("Enemy_Peahat_Larva").empty());  // no holder: keeps today's rule
}

// Two siblings 1 m apart: each is found at its own slot, by memory, not by place; the paths differ by the stride.
TEST_CASE("child probe: two siblings 1 m apart are found at their own slots") {
    Fake m;
    const std::uint64_t maker = 0x10000000, table = 0x20000000, holder = 0x30000000, slots = 0x40000000;
    const std::uint64_t a = 0x50000000, b = 0x50001000;
    m.Put(maker, 1);
    m.Put(maker + 0x270, table);
    m.Put(table + 0x40, holder);   // component 8
    m.Put(holder + 0x18, slots);   // the holder's slot array
    m.Put(slots + 0x08, a);        // item 0 (stride 0x30, the actor at +8)
    m.Put(slots + 0x38, b);        // item 1
    m.Put(a, 2);
    m.Put(a + 0x270, 0x60000000);  // the child's own table: one component pointing back to its maker
    m.Put(0x60000000, 0x61000000);
    m.Put(0x61000010, maker);
    m.Put(b, 3);
    const auto fa = CoopChildProbe::FindPaths(m, maker, a);
    const auto fb = CoopChildProbe::FindPaths(m, maker, b);
    CHECK((fa.paths.size() == 1 && fa.paths[0] == "+0x270>+0x40>+0x18>+0x8"));
    CHECK((fb.paths.size() == 1 && fb.paths[0] == "+0x270>+0x40>+0x18>+0x38"));
    CHECK(!fa.budget);
    const auto back = CoopChildProbe::FindPaths(m, a, maker);
    CHECK((back.paths.size() == 1 && back.paths[0] == "+0x270>+0>+0x10"));
    CHECK(CoopChildProbe::FindPaths(m, maker, 0x77777777).paths.empty());  // a stranger: nowhere
}

// The root's other fields are searched but not followed; the budget stops a runaway search and says so.
TEST_CASE("child probe: the root follows only its table, the budget says so") {
    Fake m;
    m.Put(0x10000000 + 0x100, 0x20000000);  // a pointer on the actor that is not its table
    m.Put(0x20000000, 0x50000000);
    CHECK(CoopChildProbe::FindPaths(m, 0x10000000, 0x50000000).paths.empty());
    m.Put(0x10000000 + 0x108, 0x50000000);  // the child right on the actor
    CHECK(CoopChildProbe::FindPaths(m, 0x10000000, 0x50000000).paths[0] == "+0x108");
    CoopChildProbe::Limits tight;
    tight.max_blocks = 1;
    m.Put(0x10000000 + 0x270, 0x30000000);
    m.Put(0x30000000, 0x31000000);
    m.Put(0x31000000, 0x51000000);
    const auto f = CoopChildProbe::FindPaths(m, 0x10000000, 0x51000000, tight);
    CHECK((f.paths.empty() && f.budget));
}

TEST_CASE("child probe: the line names child, maker, holder, item, state") {
    CoopChildProbe::Found slot, back;
    slot.paths = {"+0x270>+0x40>+0x18>+0x8"};
    const auto* h = CoopChildProbe::MakersOf("Enemy_Floormaster_Little")[0];
    const std::string s = CoopChildProbe::Line("Enemy_Floormaster_Little", 0x50000000, "Enemy_Floormaster", 0xabc,
                                               0x10000000, *h, slot, back, 6, 1500);
    CHECK(s == "child Enemy_Floormaster_Little 0x50000000 of Enemy_Floormaster#0xabc 0x10000000 holder Little "
               "(0xabf86a0d, max 3, recreate) item +0x270>+0x40>+0x18>+0x8 back none state 6 after maker 1500 ms");
}

// fix-phantom-ganon-nonowner-0152: the slot is read from the maker's ActorHolder table (main+0x2db7f60), laid out here
// as the lane logs show it (Phantom Ganon's horse: entries +0x60 is the slot's record, the actor in its word 8).
namespace {
constexpr std::uint64_t kMaker = 0x10000000, kTable = 0x20000000, kHolderAt = 0x30000000, kEntriesAt = 0x40000000;
constexpr std::uint32_t kHorse = 0x7b39ce95u;  // Murmur3("Horse")
struct Holders {
    Fake m;
    explicit Holders(std::uint32_t capacity) {
        m.Put(kMaker + 0x270, kTable);
        m.Put(kTable + 0x110, kHolderAt);
        m.Put(kHolderAt + 0x28, kEntriesAt);
        m.Put(kHolderAt + 0x30, std::uint64_t{capacity} << 32);
        for (std::uint32_t i = 0; i < capacity; ++i) m.Put(kEntriesAt + i * 0x20, 0);
    }
    // A holder at place `at` of the table with `slots` empty slots.
    void Holder(std::uint32_t at, std::uint32_t hash, std::uint32_t slots) {
        const std::uint64_t entry = kEntriesAt + at * 0x20;
        m.Put(entry, hash);
        m.Put(entry + 0x10, slots);
        m.Put(entry + 0x18, List(at));
        for (std::uint32_t i = 0; i < slots; ++i) {
            m.Put(List(at) + i * 8, Slot(at, i));
            m.Put(Slot(at, i) + 0x18, 0);
            m.Put(Slot(at, i) + 0x38, 0xffffffffu);
        }
    }
    void Link(std::uint32_t at, std::uint32_t slot, std::uint64_t actor, std::uint32_t generation = 5) {
        const std::uint64_t record = 0x60000000 + at * 0x10000 + slot * 0x100;
        m.Put(Slot(at, slot) + 0x30, record);
        m.Put(Slot(at, slot) + 0x38, generation);
        m.Put(record + 0x40, actor);
        m.Put(record + 0x48, 5);
    }
    static std::uint64_t List(std::uint32_t at) { return 0x50000000 + at * 0x10000; }
    static std::uint64_t Slot(std::uint32_t at, std::uint32_t i) { return List(at) + 0x1000 + i * 0x40; }
};
}  // namespace

TEST_CASE("child slot: the item is the place in the holder's list, whatever other links the maker has to the child") {
    const std::uint64_t horse = 0x70000000;
    Holders a(1), b(1);
    a.Holder(0, kHorse, 1);
    b.Holder(0, kHorse, 1);
    a.Link(0, 0, horse);
    b.Link(0, 0, horse);
    // Game B's Phantom Ganon has his AI's link to the horse already (rc4, profileB: +0xa8>+0x90>+0x10, item 2), game
    // A's not yet (item 8): the same slot all the same.
    b.m.Put(kTable + 0xa8, 0x71000000);
    b.m.Put(0x71000090, 0x72000000);
    b.m.Put(0x72000010, 0x73000000);
    b.m.Put(0x73000010, horse);
    const auto sa = CoopChildProbe::FindSlot(a.m, kMaker, horse, kHorse);
    const auto sb = CoopChildProbe::FindSlot(b.m, kMaker, horse, kHorse);
    REQUIRE(sa.item);
    REQUIRE(sb.item);
    CHECK(*sa.item == 0);
    CHECK(*sb.item == 0);
}

TEST_CASE("child slot: siblings have their own items, holders their own lists, a taken place in the table is passed") {
    Holders h(3);
    const std::uint32_t egg = 7, other = 10;  // both 1 mod 3: the second one sits in the next place
    h.Holder(1, other, 1);
    h.Holder(2, egg, 3);
    h.Link(1, 0, 0x70001000);
    for (std::uint32_t i = 0; i < 3; ++i) h.Link(2, i, 0x70000000 + i * 0x100);
    for (std::uint32_t i = 0; i < 3; ++i) {
        const auto s = CoopChildProbe::FindSlot(h.m, kMaker, 0x70000000 + i * 0x100, egg);
        REQUIRE(s.item);
        CHECK(int{*s.item} == int(i));
    }
    CHECK_FALSE(CoopChildProbe::FindSlot(h.m, kMaker, 0x70001000, egg).item);  // the other holder's
    CHECK(CoopChildProbe::FindSlot(h.m, kMaker, 0x70001000, other).item);
    CHECK_FALSE(CoopChildProbe::FindSlot(h.m, kMaker, 0x70000000, 4).item);  // no such holder: the search ends
}

TEST_CASE("child slot: a slot still being filled is told, a stranger or a stale link is no slot") {
    Holders h(1);
    h.Holder(0, kHorse, 1);
    const std::uint64_t horse = 0x70000000;
    auto s = CoopChildProbe::FindSlot(h.m, kMaker, horse, kHorse);
    CHECK((!s.item && !s.pending));  // empty, nothing asked for
    h.m.Put(Holders::Slot(0, 0) + 0x18, 0x74000000);  // its create runs
    s = CoopChildProbe::FindSlot(h.m, kMaker, horse, kHorse);
    CHECK((!s.item && s.pending));
    h.Link(0, 0, horse);
    s = CoopChildProbe::FindSlot(h.m, kMaker, horse, kHorse);
    CHECK((s.item && !s.pending));
    s = CoopChildProbe::FindSlot(h.m, kMaker, 0x77777000, kHorse);  // made by name, in nobody's slot
    CHECK((!s.item && !s.pending));
    h.Link(0, 0, horse, 4);  // the record is another actor's by now
    CHECK_FALSE(CoopChildProbe::FindSlot(h.m, kMaker, horse, kHorse).item);
    CHECK_FALSE(CoopChildProbe::FindSlot(Fake{}, kMaker, horse, kHorse).item);  // unreadable
}

TEST_CASE("child slot: a copy maker's own fill is stopped at the create, by the holder table (design-child-ids-0142 P2)") {
    using CoopChildProbe::IsHolderChild;
    using CoopChildProbe::StopsChildCreate;
    CHECK(IsHolderChild("Enemy_Floormaster_Little"));
    CHECK(IsHolderChild("Enemy_DungeonBoss_Gohma_Egg"));
    CHECK(IsHolderChild("Enemy_MiddleBoss_Poe_Meg_Dummy"));
    CHECK_FALSE(IsHolderChild("Enemy_Octorok"));
    // A copy maker's own child: stopped (the owner's comes by its slot).
    CHECK(StopsChildCreate("Enemy_Floormaster_Little", "Enemy_Floormaster", false));
    CHECK(StopsChildCreate("Enemy_DungeonBoss_Gohma_Egg", "Enemy_DungeonBoss_Gohma", false));
    CHECK(StopsChildCreate("Enemy_Leever", "Enemy_Leever_Big", false));
    // The owner announced a child of that maker we have not bound: made, bound by its slot (design section 2).
    CHECK_FALSE(StopsChildCreate("Enemy_Floormaster_Little", "Enemy_Floormaster", false, true));
    // Ours: made (we share it with its slot).
    CHECK_FALSE(StopsChildCreate("Enemy_Floormaster_Little", "Enemy_Floormaster", true));
    // The shared thing in the frame is no holder maker of that child (another enemy nearby): made, slot rules decide.
    CHECK_FALSE(StopsChildCreate("Enemy_Floormaster_Little", "Enemy_Leever_Big", false));
    CHECK_FALSE(StopsChildCreate("Enemy_Floormaster_Little", "", false));
    // Gohma's larva: held by both egg kinds.
    CHECK(StopsChildCreate("Enemy_Gohma_Larva", "Enemy_Gohma_Egg", false));
    CHECK(StopsChildCreate("Enemy_Gohma_Larva", "Enemy_DungeonBoss_Gohma_Egg", false));
    // A boss part every game's own boss makes as she loads: a copy boss makes hers too.
    CHECK_FALSE(StopsChildCreate("Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade", false));
    for (const auto n : CoopChildProbe::kEachGamesOwn) CHECK(IsHolderChild(n));  // (real rows of the table)
}
