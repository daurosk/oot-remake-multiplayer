// Tests for the ELinkUserCreate heap reader and rule (lichii/hook/coop_elink_heap.h, fix-crash-as-custom-param-0144)
// against a made-up game memory: the singleton, the heap, its name and its free list. No game.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>

#include "coop_elink_heap.h"

namespace eh = CoopELinkHeap;

namespace {
constexpr std::uint64_t kMain = 0x80004000;
constexpr std::uint64_t kSystem = 0x10000000;
constexpr std::uint64_t kHeap = 0x20000000;
constexpr std::uint64_t kStart = 0x20001000;
constexpr std::uint64_t kSize = 0x80000;
constexpr std::uint64_t kNameAt = 0x30000000;
constexpr std::int32_t kLink = 0x20;   // node = block + kLink (its next at +8, past the size at block + 0x18)

struct Fake {
    std::map<std::uint64_t, std::uint8_t> mem;
    void Put(std::uint64_t a, const void* p, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = static_cast<const std::uint8_t*>(p)[i];
    }
    void Q(std::uint64_t a, std::uint64_t v) { Put(a, &v, 8); }
    bool Read(std::uint64_t a, void* out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    eh::ReadFn Fn() const { return [this](std::uint64_t a, void* o, std::size_t n) { return Read(a, o, n); }; }
};

// A heap whose free blocks (at block addresses `at`, sizes `sizes`) are listed in that order.
Fake Make(std::initializer_list<std::pair<std::uint64_t, std::uint64_t>> blocks) {
    Fake f;
    f.Q(kMain + eh::kSystemInstance, kSystem);
    f.Q(kSystem + eh::kSystemUserCreateHeap, kHeap);
    f.Q(kHeap, kMain + eh::kHeapVtable);
    f.Q(kHeap + eh::kHeapName, kNameAt);
    f.Put(kNameAt, "ELinkUserCreate", 16);
    f.Q(kHeap + eh::kHeapStart, kStart);
    f.Q(kHeap + eh::kHeapSize, kSize);
    f.Put(kHeap + eh::kFreeLinkOffset, &kLink, 4);
    const std::uint64_t sentinel = kHeap + eh::kFreeList;
    std::uint64_t prev = sentinel;
    for (const auto& [at, size] : blocks) {
        const std::uint64_t node = at + kLink;
        f.Q(prev + eh::kNodeNext, node);
        f.Q(at + eh::kBlockSize, size);
        prev = node;
    }
    f.Q(prev + eh::kNodeNext, sentinel);
    return f;
}
}  // namespace

TEST_CASE("elink heap: free is the sum of the free blocks, largest the widest one") {
    const Fake f = Make({{kStart + 0x100, 0x4000}, {kStart + 0x8000, 0x30000}, {kStart + 0x50000, 0x1000}});
    const eh::Reading r = eh::Read(f.Fn(), kMain);
    REQUIRE(r.ok);
    CHECK(r.heap == kHeap);
    CHECK(r.size == kSize);
    CHECK(r.free == 0x35000);
    CHECK(r.largest == 0x30000);
    CHECK(r.blocks == 3);
    CHECK(eh::Line(r, eh::kNeedDefault, 2) ==
          "ELinkUserCreate heap free 212 KB, largest 192 KB of 512 KB (3 blocks), need 64 KB, our Player-effect bodies 2");
}

TEST_CASE("elink heap: a full heap (no free block) reads as 0 free") {
    const Fake f = Make({});
    const eh::Reading r = eh::Read(f.Fn(), kMain);
    REQUIRE(r.ok);
    CHECK(r.free == 0);
    CHECK(r.largest == 0);
    CHECK(eh::Decide(r, true, eh::kNeedDefault) == eh::Verdict::wait);
}

TEST_CASE("elink heap: anything that does not fit is not readable (another build, a list changing under the walk)") {
    {
        Fake f = Make({{kStart + 0x100, 0x4000}});
        f.Q(kHeap, kMain + 0x1234);  // another heap class
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
    }
    {
        Fake f = Make({{kStart + 0x100, 0x4000}});
        f.Put(kNameAt, "OtherHeapName!!", 16);
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
    }
    {
        Fake f = Make({{kStart + 0x100, 0x4000}});
        f.Q(kStart + 0x100 + kLink + eh::kNodeNext, 0x50000000);  // a node outside the heap
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
    }
    {
        Fake f = Make({{kStart + 0x100, 0x4000}});
        f.Q(kStart + 0x100 + kLink + eh::kNodeNext, kStart + 0x100 + kLink);  // a loop: stops at kMaxNodes
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
    }
    {
        Fake f = Make({{kStart + 0x100, kSize + 1}});  // a size bigger than the heap
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
    }
    {
        Fake f;  // no ELink system yet (boot)
        CHECK_FALSE(eh::Read(f.Fn(), kMain).ok);
        CHECK(eh::Decide(eh::Read(f.Fn(), kMain), true, eh::kNeedDefault) == eh::Verdict::unknown);
        CHECK(eh::Line(eh::Reading{}, eh::kNeedDefault, 0) ==
              "ELinkUserCreate heap not readable, need 64 KB, our Player-effect bodies 0");
    }
}

TEST_CASE("elink heap: the shown body needs one user's room, a hidden one two (the last room is the shown body's)") {
    eh::Reading r;
    r.ok = true;
    r.size = kSize;
    const std::uint64_t need = 64 * 1024;
    r.largest = need - 1;
    CHECK(eh::Decide(r, true, need) == eh::Verdict::wait);
    CHECK(eh::Decide(r, false, need) == eh::Verdict::wait);
    r.largest = need;
    CHECK(eh::Decide(r, true, need) == eh::Verdict::make);
    CHECK(eh::Decide(r, false, need) == eh::Verdict::wait);
    r.largest = 2 * need;
    CHECK(eh::Decide(r, false, need) == eh::Verdict::make);
    // Free in many small blocks is no room: the user's arrays are one alloc each.
    r.free = 4 * need;
    r.largest = need / 2;
    CHECK(eh::Decide(r, true, need) == eh::Verdict::wait);
}

TEST_CASE("elink heap: the need is raised to what a made body took, only for a plausible user's size") {
    CHECK(eh::Learn(eh::kNeedDefault, 300 * 1024, 200 * 1024) == 100 * 1024);
    CHECK(eh::Learn(eh::kNeedDefault, 300 * 1024, 260 * 1024) == eh::kNeedDefault);  // less: kept
    CHECK(eh::Learn(eh::kNeedDefault, 300 * 1024, 299 * 1024) == eh::kNeedDefault);  // under kNeedMin: noise
    CHECK(eh::Learn(eh::kNeedDefault, 400 * 1024, 100 * 1024) == eh::kNeedDefault);  // over kNeedMax: others too
    CHECK(eh::Learn(eh::kNeedDefault, 100 * 1024, 200 * 1024) == eh::kNeedDefault);  // freed meanwhile
}

TEST_CASE("elink heap: the actors whose row names Link's effect user") {
    CHECK(eh::IsPlayerEffectActor("CoopPuppet_Adult_C006_Pvp"));
    CHECK(eh::IsPlayerEffectActor("CoopPuppet_Child"));
    CHECK(eh::IsPlayerEffectActor("CoopPuppet_Child_Red_NoLift_Pvp"));
    CHECK(eh::IsPlayerEffectActor("CoopNative_Adult_Pvp"));
    CHECK(eh::IsPlayerEffectActor("Player_Child"));
    CHECK_FALSE(eh::IsPlayerEffectActor("PouchPlayer_Adult"));   // the stand-in: no effect user (its fallback)
    CHECK_FALSE(eh::IsPlayerEffectActor("CoopFormFoe_Stalchild"));
    CHECK_FALSE(eh::IsPlayerEffectActor("CoopShot_Seed"));
    CHECK_FALSE(eh::IsPlayerEffectActor(""));
}
