// SPDX-License-Identifier: GPL-3.0-or-later
// design-child-ids-0142 phase 0: the holder table and the child probe's path search (coop_child_probe.h).

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "coop_child_probe.h"

namespace {

// A fake guest memory: u64 words by address; a read fails where nothing was written.
struct Fake {
    std::map<std::uint64_t, std::uint64_t> words;
    void Put(std::uint64_t at, std::uint64_t v) { words[at] = v; }
    bool operator()(std::uint64_t at, void* out, std::size_t size) const {
        auto it = words.lower_bound(at);
        if (it == words.end() || it->first >= at + size) return false;  // an unmapped block
        std::memset(out, 0, size);
        auto* w = static_cast<std::uint64_t*>(out);
        for (; it != words.end() && it->first < at + size; ++it) w[(it->first - at) / 8] = it->second;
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

// design-child-ids-0142 phase 1: the slot read. The search's first path is the slot (prefix + item); a learned prefix
// finds a later sibling with one block read; a stranger is in no slot.
TEST_CASE("child slot: found by search, then through the learned prefix") {
    Fake m;
    const std::uint64_t maker = 0x10000000, table = 0x20000000, holder = 0x30000000, slots = 0x40000000;
    const std::uint64_t a = 0x50000000, b = 0x50001000;
    m.Put(maker, 1);
    m.Put(maker + 0x270, table);
    m.Put(table + 0x40, holder);
    m.Put(holder + 0x18, slots);
    m.Put(slots + 0x08, a);  // item 1 (word 1)
    m.Put(slots + 0x38, b);  // item 7
    m.Put(a, 2);
    m.Put(b, 3);
    const auto limits = CoopChildProbe::SlotLimits();
    const auto sa = CoopChildProbe::FindSlot(m, maker, a, nullptr, limits);
    REQUIRE(sa);
    CHECK(sa->prefix == std::vector<std::uint64_t>{0x270, 0x40, 0x18});
    CHECK(sa->item == 1);
    const auto sb = CoopChildProbe::FindSlot(m, maker, b, &sa->prefix, limits);
    REQUIRE(sb);
    CHECK(sb->prefix == sa->prefix);
    CHECK(sb->item == 7);
    CHECK(CoopChildProbe::FollowPrefix(m, maker, sa->prefix) == slots);
    CHECK_FALSE(CoopChildProbe::FindSlot(m, maker, 0x77777000, &sa->prefix, limits));
    // A learned prefix that leads nowhere for this maker: the search still finds it.
    const std::vector<std::uint64_t> wrong{0x270, 0x48};
    const auto again = CoopChildProbe::FindSlot(m, maker, b, &wrong, limits);
    REQUIRE(again);
    CHECK(again->item == 7);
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
    // Each is a real row of the holder table (a name typed wrong would do nothing).
    for (const std::string_view n : CoopChildProbe::kEachGamesOwn) {
        CAPTURE(n);
        CHECK(IsHolderChild(n));
    }
}

// The rule takes Barinade's 3 parts off the slots and nothing else: every other child a maker holds still goes by its slot.
TEST_CASE("child slot: a normal room's enemies and a boss's fight-made children keep their slots") {
    using CoopChildProbe::IsEachGamesOwn;
    for (const std::string_view n :
         {"Enemy_Leever", "Enemy_Floormaster_Little", "Enemy_Floormaster_Little_Truth", "Enemy_Biri",
          "Enemy_DeadHand_Hand", "Enemy_Gohma_Larva", "Enemy_Dodongo_Attention", "Enemy_Tailpasaran_Attention",
          "Enemy_DungeonBoss_Gohma_Egg", "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_Shabom_BigOctoChild",
          "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter",  // (made anew for each roll)
          "Enemy_MiddleBoss_Poe_Meg_Dummy", "Enemy_MiddleBoss_FlareDancer_FireBody",
          "Enemy_DungeonBoss_Morpha_Tentacle",
          // Other bosses' parts keep their slots (the order rule was never shown in a game for them).
          "Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_RightHand",
          "Enemy_DungeonBoss_Dodongo_Attention", "Enemy_DungeonBoss_Ganon_Attention",
          "Enemy_DungeonBoss_Ganon_LegAttention", "Enemy_DungeonBoss_Morpha_Attention",
          "Enemy_DungeonBoss_Morpha_Attention_Spin", "Enemy_MiddleBoss_BigOcto_Attention", "Enemy_PhantomGanonHorse"}) {
        CAPTURE(n);
        CHECK(CoopChildProbe::IsHolderChild(n));
        CHECK_FALSE(IsEachGamesOwn(n));
    }
    CHECK(std::size(CoopChildProbe::kEachGamesOwn) == 3);
}
