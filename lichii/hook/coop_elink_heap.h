// SPDX-License-Identifier: GPL-3.0-or-later
// fix-crash-as-custom-param-0144 (reports/rca-crash-as-custom-param-0144.md): the game's one ELinkUserCreate heap, from
// which every live actor's effect (ELink) user is made. When it is full the game's user setup gets NULL (main+0x6c14c4
// skips the key-state array) and still writes through it (main+0x10cb20, getCustomParamValueBool): the create-thread
// crash of bot rows 1234/1238, right after one of our Player-effect bodies was asked for. Read from main 1.1.1
// (build e0f3ccfaf50065ae), 2026-12-14:
// - the ELink system singleton: .bss main+kSystemInstance (its create main+0xfb6b40: ldr x0,[x22,#0xe0] / str x20,[x22,#0xe0]).
// - [system + 0xa0] = the ELinkUserCreate heap: the effect module's init main+0x3b31a00 makes it (main+0x3b31c78, size
//   0x80000 unless the module config's +0x40 says otherwise, name main+0x3ddd850) and stores it at module+0x128 and at
//   [module+0xe8]+0xa0, where [module+0xe8] is that singleton (main+0x3b31b1c..0x3b31b20, 0x3b31c7c..0x3b31c88).
// - the heap (made by main+0x9bfb20): +0x00 vtable main+kHeapVtable (main+0x9bfc40..0x9bfc50), +0x20 name (const char*),
//   +0x28 start, +0x30 size; the free blocks a list: sentinel +0xb0, first node [+0xb8], node [+8] next, block = node -
//   s32 [+0xc4], block size [block + 0x18] (getFreeSize = vtable+0x80 = main+0x34716d0: the sum of them; the largest
//   one bounds what one alloc can get, main+0x9c0480).
// Pure: reads through the given ReadFn only (no lock taken, no game call, no write). A read that does not fit (another
// build, a list changing under the walk) is ok=false: the caller then never waits on it.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace CoopELinkHeap {

using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;

inline constexpr std::uint64_t kSystemInstance = 0x4e840e0;   // main+: the ELink system singleton's pointer
inline constexpr std::uint64_t kSystemUserCreateHeap = 0xa0;  // system -> the ELinkUserCreate heap
inline constexpr std::uint64_t kHeapVtable = 0x4bf77a8;       // main+: the heap's class
inline constexpr std::uint64_t kHeapName = 0x20, kHeapStart = 0x28, kHeapSize = 0x30;
inline constexpr std::uint64_t kFreeList = 0xb0;              // sentinel; [+8] the first node
inline constexpr std::uint64_t kFreeLinkOffset = 0xc4;        // s32: node - this = the block
inline constexpr std::uint64_t kNodeNext = 0x8;
inline constexpr std::uint64_t kBlockSize = 0x18;
inline constexpr int kMaxNodes = 4096;
inline constexpr std::string_view kName = "ELinkUserCreate";

// One Player effect user's need. Not measured yet in a game (the RCA's open point): 64 KB to start, raised by what a
// made body is seen to take (Learn), never above kNeedMax.
inline constexpr std::uint64_t kNeedDefault = 64 * 1024;
inline constexpr std::uint64_t kNeedMin = 4 * 1024;
inline constexpr std::uint64_t kNeedMax = 128 * 1024;

struct Reading {
    bool ok = false;
    std::uint64_t heap = 0, size = 0, free = 0, largest = 0;
    int blocks = 0;
};

inline Reading Read(const ReadFn& read, std::uint64_t main_base) {
    Reading r;
    std::uint64_t system = 0, heap = 0, vtable = 0, name = 0, start = 0, size = 0;
    if (!read(main_base + kSystemInstance, &system, 8) || system == 0 ||
        !read(system + kSystemUserCreateHeap, &heap, 8) || heap == 0 || !read(heap, &vtable, 8) ||
        vtable != main_base + kHeapVtable || !read(heap + kHeapName, &name, 8) || name == 0 ||
        !read(heap + kHeapStart, &start, 8) || !read(heap + kHeapSize, &size, 8) || size == 0) {
        return r;
    }
    char text[kName.size() + 1] = {};
    if (!read(name, text, sizeof text) || std::string_view(text, kName.size()) != kName || text[kName.size()] != 0) {
        return r;
    }
    std::int32_t offset = 0;
    std::uint64_t node = 0;
    const std::uint64_t sentinel = heap + kFreeList;
    if (!read(heap + kFreeLinkOffset, &offset, 4) || !read(sentinel + kNodeNext, &node, 8)) return r;
    const auto inside = [&](std::uint64_t a) { return a >= start && a < start + size; };
    std::uint64_t free = 0, largest = 0;
    int blocks = 0;
    while (node != sentinel) {
        if (++blocks > kMaxNodes || !inside(node)) return r;
        const std::uint64_t block = node - static_cast<std::int64_t>(offset);
        std::uint64_t bytes = 0;
        if (!inside(block) || !read(block + kBlockSize, &bytes, 8) || bytes > size) return r;
        free += bytes;
        if (bytes > largest) largest = bytes;
        if (free > size || !read(node + kNodeNext, &node, 8)) return r;
    }
    r.ok = true;
    r.heap = heap;
    r.size = size;
    r.free = free;
    r.largest = largest;
    r.blocks = blocks;
    return r;
}

// An actor whose ActorInfo row names Link's own effect user (build.py info_row keeps the player's ELinkUserName): our
// puppets of every kind (plain, _Pvp, _NoLift, _Carry, Quiet, skins, characters) and the real Player copies
// (CoopNative_*), and the game's Player rows. The stand-ins (PouchPlayer_*) and the spawn Director's shots and impacts
// are not: their rows drop it or name their own small user.
inline bool IsPlayerEffectActor(std::string_view name) {
    return name.rfind("CoopPuppet_", 0) == 0 || name.rfind("CoopNative_", 0) == 0 || name == "Player_Child" ||
           name == "Player_Adult";
}

// make: room for it; wait: not now (asked again later, never made into a NULL); unknown: the heap is not readable, so
// nothing is held (the game before this fix). A body that SHOWS a player needs one user's room; a hidden one (a donor,
// a fresh spare, one made parked) needs two, so the last user's room is always left to the shown body.
enum class Verdict { make, wait, unknown };
inline Verdict Decide(const Reading& r, bool shown, std::uint64_t need) {
    if (!r.ok) return Verdict::unknown;
    return r.largest >= (shown ? need : 2 * need) ? Verdict::make : Verdict::wait;
}

// What a made body took (free before its create minus free once it is live): the need, raised to it when it is a
// plausible user's size; anything else (others freed or took memory meanwhile) leaves it.
inline std::uint64_t Learn(std::uint64_t need, std::uint64_t before, std::uint64_t after) {
    if (before <= after) return need;
    const std::uint64_t took = before - after;
    if (took < kNeedMin || took > kNeedMax) return need;
    return took > need ? took : need;
}

inline std::string Kb(std::uint64_t bytes) { return std::to_string((bytes + 1023) / 1024) + " KB"; }

// `ELinkUserCreate heap free N KB, largest N KB of N KB (N blocks), need N KB, our Player-effect bodies N`
inline std::string Line(const Reading& r, std::uint64_t need, int ours) {
    const std::string tail = ", need " + Kb(need) + ", our Player-effect bodies " + std::to_string(ours);
    if (!r.ok) return "ELinkUserCreate heap not readable" + tail;
    return "ELinkUserCreate heap free " + Kb(r.free) + ", largest " + Kb(r.largest) + " of " + Kb(r.size) + " (" +
           std::to_string(r.blocks) + " blocks)" + tail;
}

}  // namespace CoopELinkHeap
