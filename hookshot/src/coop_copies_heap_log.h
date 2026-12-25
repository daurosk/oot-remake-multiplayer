// SPDX-License-Identifier: GPL-3.0-or-later
// fix-trial-powers-0152: how much room is left in the heap the game makes our actor copies in. The copies' slots went from
// 36 to 84 (lichii/hook/coop_spawn.h kSlots), so the log says the lowest free memory seen. LOG ONLY.
// Not the scene heap (coop_scene_heap_log.h): that one is taken whole by the placement manager and reads 0 KB in every play
// scene. Read from main 1.1.1 (build e0f3ccfaf50065ae), 2026-12-23:
// - requestCreateActorAsync main+0x372a70 takes the heap of the create argument (+0x90), else with argument byte +0x50 == 1
//   the manager's [+0x30], else the manager's [+0x28] (main+0x372cc8). Our creates (CoopPuppet::Director::Create) set
//   neither. A type's own heap ([type + 0x18], main+0x373064) goes first for the actor's instance; so the line also counts
//   how many of our live copies lie inside this heap: all of them = it is the right one.
// - [manager + 0x28] = "ActorInstanceHeap" (main+0x3adba0c..0x3adba58). Every heap: +0x20 its name. In a running game its
//   class is kBinVtable (rc-selftest-0152, 2026-12-23), made at main+0x9c05c0: [heap + 0xb0] = the allocator, u64 +0x1ee8
//   its free bytes (getFreeSize main+0x3475c80); free blocks in 32 x 32 bins by size: u32 +0x40 the rows with a block, u32
//   +0x44 + 4 * row the row's bins with one, +0xc0 + 0x100 * row + 8 * bin the bin's first block; a block: u32 kBlockMagic,
//   s32 +4 its size and s32 +0x14 the way to the next one (a ring), both in 8 bytes, 0x20 bytes of head. The largest block
//   is in the highest bin (main+0x688cb0 reads only that one), so its read is short.
// - The game's other way to make it (main+0x9bf710) gives CoopSceneHeapLog's list class: s32 +0xc0 its free blocks' number.
// The game makes and frees memory while this reads. A list walk counts only when its blocks are as many as the heap says
// before and after it. A bin's block is out of its bin for a moment while it is cut, which would read as a false low, so the
// largest of kLooks looks is taken. Pure: reads through the given ReadFn only. The caller gates the build.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "coop_scene_heap_log.h"

namespace CoopCopiesHeapLog {

using ReadFn = CoopSceneHeapLog::ReadFn;

inline constexpr std::uint64_t kInstanceHeap = 0x28;   // the actor manager -> "ActorInstanceHeap"
inline constexpr std::uint64_t kName = 0x20, kFreeCount = 0xc0;
inline constexpr int kTries = 4;
inline constexpr std::uint64_t kBinVtable = 0x4bf79e8;   // main+
inline constexpr std::uint64_t kAllocator = 0xb0, kBinFree = 0x1ee8, kRows = 0x40, kRowBins = 0x44, kBins = 0xc0;
inline constexpr std::uint64_t kBlockUnits = 0x4, kBlockNext = 0x14, kBlockHead = 0x20;
inline constexpr std::uint32_t kBlockMagic = 0xd15ab1ed;
inline constexpr int kLooks = 4, kMaxInBin = 4096;
inline constexpr std::uint64_t kStepBytes = 256 * 1024;   // a new lowest is said from this much lower on (or 5 %)

struct Reading {
    CoopSceneHeapLog::Heap heap;
    std::string name;
    std::uint64_t vtable = 0;        // main+: the class (0: no heap)
    std::uint64_t start = 0;
    std::size_t copies = 0, inside = 0;   // our live copies; those of them in this heap
};

// The largest free block of the bin class's allocator (0: none); nothing when a read failed or the bin changed under it.
inline std::optional<std::uint64_t> LargestInBins(const ReadFn& read, std::uint64_t allocator, std::uint64_t start,
                                                  std::uint64_t size) {
    std::uint32_t rows = 0, bins = 0;
    std::uint64_t first = 0, largest = 0;
    if (!read(allocator + kRows, &rows, 4)) return std::nullopt;
    if (rows == 0) return 0;
    const std::uint64_t row = 31 - static_cast<std::uint64_t>(std::countl_zero(rows));
    if (!read(allocator + kRowBins + 4 * row, &bins, 4) || bins == 0) return std::nullopt;
    const std::uint64_t bin = 31 - static_cast<std::uint64_t>(std::countl_zero(bins));
    if (!read(allocator + kBins + 0x100 * row + 8 * bin, &first, 8)) return std::nullopt;
    std::uint64_t block = first;
    for (int i = 0; i < kMaxInBin; ++i) {
        std::uint32_t magic = 0;
        std::int32_t units = 0, next = 0;
        if (block < start || block - start >= size || !read(block, &magic, 4) || magic != kBlockMagic ||
            !read(block + kBlockUnits, &units, 4) || !read(block + kBlockNext, &next, 4) || units <= 0 ||
            static_cast<std::uint64_t>(units) * 8 > size - (block - start)) {
            return std::nullopt;
        }
        const std::uint64_t bytes = static_cast<std::uint64_t>(units) * 8;
        largest = std::max(largest, bytes > kBlockHead ? bytes - kBlockHead : 0);
        block += static_cast<std::uint64_t>(static_cast<std::int64_t>(next) * 8);
        if (block == first) return largest;
    }
    return std::nullopt;
}

inline CoopSceneHeapLog::Heap ReadBins(const ReadFn& read, std::uint64_t heap) {
    CoopSceneHeapLog::Heap h;
    std::uint64_t start = 0, size = 0, allocator = 0, free = 0;
    if (!read(heap + CoopSceneHeapLog::kStart, &start, 8) || !read(heap + CoopSceneHeapLog::kSize, &size, 8) || size == 0 ||
        !read(heap + CoopSceneHeapLog::kInside, &h.inside, 4) || !read(heap + kAllocator, &allocator, 8) ||
        allocator == 0) {
        return h;
    }
    std::optional<std::uint64_t> largest;
    for (int i = 0; i < kLooks; ++i) {
        if (i != 0) std::this_thread::yield();
        if (const auto l = LargestInBins(read, allocator, start, size)) largest = std::max(largest.value_or(0), *l);
    }
    if (!largest || !read(allocator + kBinFree, &free, 8) || free > size) return h;
    h.ok = true;
    h.heap = heap;
    h.size = size;
    h.free = free;
    h.largest = *largest;
    return h;
}

// `manager_slot`: the address that holds the actor manager (CoopPuppet::addr::kActorManagerPtr + main).
inline Reading Read(const ReadFn& read, std::uint64_t main_base, std::uint64_t manager_slot,
                    const std::vector<std::uint64_t>& copies) {
    Reading r;
    r.copies = copies.size();
    std::uint64_t manager = 0, heap = 0, vtable = 0, name = 0;
    if (main_base == 0 || !read(manager_slot, &manager, 8) || manager == 0 ||
        !read(manager + kInstanceHeap, &heap, 8) || heap == 0 || !read(heap, &vtable, 8)) {
        return r;
    }
    r.vtable = vtable - main_base;
    if (read(heap + kName, &name, 8) && name != 0) {
        for (char c = 0; r.name.size() < 40 && read(name + r.name.size(), &c, 1) && c > 0x20 && c < 0x7f;) {
            r.name += c;
        }
    }
    const bool list = r.vtable == CoopSceneHeapLog::kListVtable;
    if (r.vtable == kBinVtable) r.heap = ReadBins(read, heap);
    for (int i = 0; i < kTries && !r.heap.ok; ++i) {
        std::int32_t before = 0, after = 0;
        if (list && !read(heap + kFreeCount, &before, 4)) return r;
        const CoopSceneHeapLog::Heap h = CoopSceneHeapLog::ReadHeap(read, main_base, heap);
        if (list && !read(heap + kFreeCount, &after, 4)) return r;
        if (h.ok && (!list || (before == after && h.blocks == static_cast<std::uint32_t>(before)))) r.heap = h;
    }
    if (r.heap.ok && read(heap + CoopSceneHeapLog::kStart, &r.start, 8)) {
        r.inside = static_cast<std::size_t>(std::count_if(copies.begin(), copies.end(), [&r](std::uint64_t a) {
            return a >= r.start && a - r.start < r.heap.size;
        }));
    }
    return r;
}

// The lowest reads since the last scene load.
class Watch {
public:
    // The line to log: the first read after a load, a lowest free memory or lowest largest block a step under the one said
    // last, and with `always` every read; else "". A heap that cannot be read is said once.
    std::string Sample(const Reading& r, bool always) {
        std::lock_guard lock(mutex_);
        if (!r.heap.ok) {
            // (a class we know: the game was busy in it, the next read answers)
            if (r.vtable == 0 || r.vtable == CoopSceneHeapLog::kListVtable || r.vtable == kBinVtable || unread_said_) {
                return {};
            }
            unread_said_ = true;
            return "copies' heap \"" + r.name + "\" not read (class main+" + Hex(r.vtable) + ")";
        }
        const bool first = !has_;
        if (first || r.heap.free < free_) {
            free_ = r.heap.free;
            free_copies_ = r.copies;
        }
        if (first || r.heap.largest < largest_) {
            largest_ = r.heap.largest;
        }
        most_copies_ = first ? r.copies : std::max(most_copies_, r.copies);
        has_ = true;
        if (!first && !always && !Lower(free_, said_free_) && !Lower(largest_, said_largest_)) return {};
        said_free_ = free_;
        said_largest_ = largest_;
        const auto kb = [](std::uint64_t b) { return std::to_string(b / 1024) + " KB"; };
        return "copies' heap \"" + r.name + "\" free " + kb(r.heap.free) + ", largest block " + kb(r.heap.largest) + " of " +
               kb(r.heap.size) + ", " + std::to_string(r.copies) + " live copies (" + std::to_string(r.inside) +
               " in it); since the load: lowest free " + kb(free_) + " with " + std::to_string(free_copies_) +
               " copies, lowest largest block " + kb(largest_) + ", most copies " + std::to_string(most_copies_);
    }
    void NewLoad() {
        std::lock_guard lock(mutex_);
        has_ = false;
    }

private:
    static bool Lower(std::uint64_t now, std::uint64_t said) {
        return now < said && said - now >= std::max(kStepBytes, said / 20);
    }
    static std::string Hex(std::uint64_t v) {
        std::string s;
        do {
            s.insert(s.begin(), "0123456789abcdef"[v & 15]);
        } while ((v >>= 4) != 0);
        return "0x" + s;
    }
    std::mutex mutex_;
    bool has_ = false, unread_said_ = false;
    std::uint64_t free_ = 0, largest_ = 0, said_free_ = 0, said_largest_ = 0;
    std::size_t free_copies_ = 0, most_copies_ = 0;
};
inline Watch& TheWatch() {
    static Watch watch;
    return watch;
}

}  // namespace CoopCopiesHeapLog
