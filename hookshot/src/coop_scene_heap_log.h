// SPDX-License-Identifier: GPL-3.0-or-later
// fix-crash-placement-stack-0152 (row 2314): the game closed as its placement thread ran its first instruction, on a
// stack at address 0. The placement manager (main+0xd5ac00) makes a heap "PlacementMgr" from the largest free block of the
// heap it is given (main+0xd5ac4c, size 0 = all of it; the scene manager hands it the scene's own heap, main+0x3baae1c),
// then its thread with a 0x20000 byte stack from that heap (main+0xd5b05c -> main+0x67dd68). The game never checks that stack, so with no room left it starts the thread at 0 +
// 0x20000. What filled the memory is not known: this reads the scene's heap for the log and the next crash record
// (coop_crash_note.h). Read from main 1.1.1 (build e0f3ccfaf50065ae), 2026-12-23:
// - main+kManagerSlot is a GOT slot -> a global (main+0x4e97648, stored at main+0xecf7fc) -> the scene manager, vtable
//   main+kManagerVtable (its constructor main+0xecf848);
// - [manager+0x1e0] = "SceneHeapParent" (main+0x3baa184); [manager+0x1e8] = the running scene's heap, made from the
//   parent's largest free block (main+0x9bd7ec, stored at main+0x9bd7f4) and gone with the scene (main+0x3baaaac..c0);
// - both heaps' classes: kListVtable, the free blocks a list (sentinel +0xb0, first node [+0xb8], node [+8] next, block =
//   node - s32 [+0xc4], its size [block+0x18]; main+0x34716d0, main+0x9c0480), or kFrameVtable, one block [+0xb0]..[+0xb8].
//   Every heap: +0x28 start, +0x30 size, u32 +0x50 the heaps made inside it.
// The game itself takes a whole heap for a moment and gives the rest back (the placement manager's too), so a low number
// alone is no fault: it is said, never warned about.
// Pure: reads through the given ReadFn only (no lock taken, no game call, no write). Build e0f3ccfa only: the caller gates.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace CoopSceneHeapLog {

using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;

inline constexpr std::uint64_t kManagerSlot = 0x4c7e178;     // main+: GOT slot -> the global -> the scene manager
inline constexpr std::uint64_t kManagerVtable = 0x4c69f98;   // main+
inline constexpr std::uint64_t kParentOffset = 0x1e0;        // manager -> SceneHeapParent
inline constexpr std::uint64_t kSceneOffset = 0x1e8;         // manager -> the running scene's heap (0: no scene)
inline constexpr std::uint64_t kListVtable = 0x4bf72c8;      // main+
inline constexpr std::uint64_t kFrameVtable = 0x4bf7400;     // main+
inline constexpr std::uint64_t kStart = 0x28, kSize = 0x30, kInside = 0x50;
inline constexpr std::uint64_t kFreeList = 0xb0, kFreeLinkOffset = 0xc4, kNodeNext = 0x8, kBlockSize = 0x18;
inline constexpr int kMaxNodes = 65536;
inline constexpr std::uint64_t kLowBytes = 1024 * 1024;      // eight of the placement thread's stacks

struct Heap {
    bool ok = false;   // false: a failed read, another class, or a list that changed under the walk
    std::uint64_t heap = 0, size = 0, free = 0, largest = 0;
    std::uint32_t inside = 0;
    std::uint32_t blocks = 0;   // the free blocks counted
};
struct Reading {
    Heap scene, parent;
    bool gone = false;   // the scene manager is there and holds no scene heap: between two scenes
};

inline Heap ReadHeap(const ReadFn& read, std::uint64_t main_base, std::uint64_t heap) {
    Heap r;
    std::uint64_t vtable = 0, start = 0, size = 0;
    std::uint32_t inside = 0;
    if (heap == 0 || !read(heap, &vtable, 8) || !read(heap + kStart, &start, 8) || !read(heap + kSize, &size, 8) ||
        !read(heap + kInside, &inside, 4) || size == 0) {
        return r;
    }
    std::uint64_t free = 0, largest = 0;
    std::uint32_t blocks = 0;
    if (vtable == main_base + kFrameVtable) {
        std::uint64_t head = 0, tail = 0;
        if (!read(heap + kFreeList, &head, 8) || !read(heap + kFreeList + 8, &tail, 8) || tail < head ||
            tail - head > size) {
            return r;
        }
        free = largest = tail - head;
    } else if (vtable == main_base + kListVtable) {
        std::int32_t offset = 0;
        std::uint64_t node = 0;
        const std::uint64_t sentinel = heap + kFreeList;
        if (!read(heap + kFreeLinkOffset, &offset, 4) || !read(sentinel + kNodeNext, &node, 8)) {
            return r;
        }
        const auto within = [&](std::uint64_t a) { return a >= start && a - start < size; };
        for (int nodes = 0; node != sentinel; ++nodes) {
            const std::uint64_t block = node - static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
            std::uint64_t bytes = 0;
            if (nodes >= kMaxNodes || !within(node) || !within(block) || !read(block + kBlockSize, &bytes, 8) ||
                bytes > size - free || !read(node + kNodeNext, &node, 8)) {
                return r;
            }
            free += bytes;
            ++blocks;
            largest = bytes > largest ? bytes : largest;
        }
    } else {
        return r;
    }
    r.ok = true;
    r.heap = heap;
    r.size = size;
    r.free = free;
    r.largest = largest;
    r.inside = inside;
    r.blocks = blocks;
    return r;
}

inline Reading Read(const ReadFn& read, std::uint64_t main_base) {
    Reading r;
    const auto ptr = [&read](std::uint64_t at) {
        std::uint64_t v = 0;
        return at != 0 && read(at, &v, sizeof v) ? v : std::uint64_t{0};
    };
    if (main_base == 0) {
        return r;
    }
    const std::uint64_t manager = ptr(ptr(main_base + kManagerSlot));
    if (manager == 0 || ptr(manager) != main_base + kManagerVtable) {
        return r;
    }
    std::uint64_t scene = 0;
    r.gone = read(manager + kSceneOffset, &scene, sizeof scene) && scene == 0;
    r.scene = ReadHeap(read, main_base, scene);
    r.parent = ReadHeap(read, main_base, ptr(manager + kParentOffset));
    return r;
}

// "scene heap free 900 KB, largest block 800 KB of 500000 KB, 12 heaps in it; its parent free 0 KB, largest block 0 KB of
// 600000 KB, 1 heaps in it"; the part not read is left out, "" when neither was.
inline std::string Line(const Reading& r) {
    const auto one = [](const char* name, const Heap& h) {
        return std::string(name) + " free " + std::to_string(h.free / 1024) + " KB, largest block " +
               std::to_string(h.largest / 1024) + " KB of " + std::to_string(h.size / 1024) + " KB, " +
               std::to_string(h.inside) + " heaps in it";
    };
    std::string out = r.scene.ok ? one("scene heap", r.scene) : std::string();
    if (r.parent.ok) {
        out += out.empty() ? one("scene heap's parent", r.parent) : "; " + one("its parent", r.parent);
    }
    return out;
}

// The reads of a scene load (twice a second): which are worth a log line, and the crash record's line.
class Watch {
public:
    // The line to log: a new scene heap's first read, and its first read with no free block of kLowBytes; else "".
    std::string Sample(const Reading& r) {
        std::lock_guard lock(mutex_);
        if (r.gone) {
            Forget();
        }
        const std::string line = Line(r);
        if (line.empty()) {
            return line;
        }
        bool say = false;
        if (r.scene.ok) {
            if (r.scene.heap != heap_ || r.scene.size > size_) {   // (a scene's heap may only shrink while it lives)
                low_said_ = false;
                has_before_ = false;
                say = true;
            } else {
                before_ = last_;
                has_before_ = true;
            }
            heap_ = r.scene.heap;
            size_ = r.scene.size;
            last_ = r.scene.largest;
            if (r.scene.largest < kLowBytes && !low_said_) {
                low_said_ = say = true;
            }
        }
        note_ = line;
        return say ? line : std::string();
    }
    // A scene load starts: the next read counts as a new heap. (The next scene's heap can have the address and size of the
    // last one, and the moment without a heap can fall between two reads.)
    void NewLoad() {
        std::lock_guard lock(mutex_);
        Forget();
    }
    // "<line>, the read before largest 4000 KB\n", or "" before the first read. No ':', '/', '\\' or '@': the crash record writes
    // a note line with one as "redacted".
    std::string NoteLine() const {
        std::lock_guard lock(mutex_);
        if (note_.empty()) {
            return {};
        }
        return note_ + (has_before_ ? ", the read before largest " + std::to_string(before_ / 1024) + " KB" : "") + "\n";
    }

private:
    void Forget() {   // (mutex_ held; the note stays: the last read is still the last)
        heap_ = size_ = 0;
        has_before_ = low_said_ = false;
    }
    mutable std::mutex mutex_;
    std::string note_;
    std::uint64_t heap_ = 0, size_ = 0, last_ = 0, before_ = 0;
    bool has_before_ = false, low_said_ = false;
};
inline Watch& TheWatch() {
    static Watch watch;
    return watch;
}

}  // namespace CoopSceneHeapLog
