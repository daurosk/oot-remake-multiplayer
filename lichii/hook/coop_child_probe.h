// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-child-ids-0142 phase 0: the holder list and the child probe (read only, LICHII_COOP_CHILD_PROBE=1).
//
// Every actor pack names its ActorHolder children (Pack/Actor <maker> ActorParam -> ActorHolderRef ->
// ActorHolderParam.ActorHoldSettings: a named holder, its child kind, MaxActors, IsAutoRecreate). coop_holders.inc is
// that list for every maker or child that is an enemy, generated from the romfs by tools/puppet_pack/holders.py.
//
// The probe answers the design's N1-N3 from the two players' logs: for each made enemy (no placement hash) of a
// child kind first seen, it looks for the child's address inside each live maker of that kind (the actor, its
// component table [+0x270] and the blocks those point to) and prints the pointer path where it sits; the same path
// for the same child place in both games is the same item (N2), siblings' paths differ by the slot stride (N1). It
// also prints the child's state and how long after its maker it appeared (N3: made early and kept asleep, state 6,
// or made when needed). Nothing is written; off unless the variable is set.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace CoopChildProbe {

struct Holder {
    std::string_view maker;   // the actor whose pack names the holder
    std::string_view holder;  // the holder's name in ActorHoldSettings ("Little")
    std::uint32_t hash;       // Murmur3 x86 32 of the holder's name (the design's slot "holder name hash")
    std::uint8_t max;         // MaxActors
    bool recreate;            // IsAutoRecreate
    std::string_view child;   // the child kind it makes
};

inline constexpr Holder kHolders[] = {
#include "coop_holders.inc"
};

inline std::span<const Holder> Holders() { return kHolders; }

// The holder rows whose child kind is `child` (a kind can be held by several makers: Enemy_Gohma_Larva by both eggs).
inline std::vector<const Holder*> MakersOf(std::string_view child) {
    std::vector<const Holder*> out;
    for (const Holder& h : kHolders) {
        if (h.child == child) out.push_back(&h);
    }
    return out;
}

// design-child-ids-0142 phase 2: a kind some holder makes (coop_holders.inc); no allocation (the create wrap asks it).
inline bool IsHolderChild(std::string_view child) {
    for (const Holder& h : kHolders) {
        if (h.child == child) return true;
    }
    return false;
}

// Barinade's parts, which each game's own boss makes once as she loads: every game has the same ones, so they take no
// slot, are never stopped at their create and never made by name. Named by a slot, a copy's own arm waits for the owner's
// word and is deleted when the owner's game has it under another id (it was seen there before she had an owner).
inline constexpr std::string_view kEachGamesOwn[] = {
    "Enemy_DungeonBoss_Barinade_Arm",
    "Enemy_DungeonBoss_Barinade_Attention",
    "Enemy_DungeonBoss_Barinade_Jellyfish",
};
inline bool IsEachGamesOwn(std::string_view child) {
    for (const std::string_view n : kEachGamesOwn) {
        if (n == child) return true;
    }
    return false;
}

// Phase 2: the create wrap's stop rule for a copy maker's own fill. `maker` is the shared thing found in the create's
// caller frame (CoopDrops::Makers::InFrame) and `maker_ours` whether our game owns it: a child of a holder of that
// maker's kind made by a copy is stopped before it exists, unless the owner announced a child of that maker we have
// not bound yet (`awaited`): then the fill is that child, bound by its slot (design 2: "a copy maker's own fill of a
// slot the owner has not announced is stopped"; an announced one is bound, so the maker's holder keeps its real child).
inline bool StopsChildCreate(std::string_view child, std::string_view maker, bool maker_ours, bool awaited = false) {
    if (maker_ours || awaited || maker.empty() || IsEachGamesOwn(child)) return false;
    for (const Holder& h : kHolders) {
        if (h.child == child && h.maker == maker) return true;
    }
    return false;
}

// The kill switch of design-child-ids-0142 (LICHII_COOP_CHILD_SLOTS=0): any thread.
inline bool ChildSlotsOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_CHILD_SLOTS");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

inline bool IsMaker(std::string_view name) {
    for (const Holder& h : kHolders) {
        if (h.maker == name) return true;
    }
    return false;
}

// Where the search looks. Depth 0 is the root actor: its own fields are searched, and only its component table
// pointer (+0x270, coop_objects.cpp kActorComponents) is followed (every other actor field would fan out the search
// without a known reason). Depth 1 is the component table, 2 a component, 3 and 4 the blocks a component points to.
struct Limits {
    std::uint64_t follow_at_root = 0x270;
    std::size_t bytes[5] = {0x800, 0x400, 0x200, 0x100, 0x80};
    std::size_t max_depth = 4;     // blocks at this depth are searched, not followed
    std::size_t max_blocks = 60000;
    std::size_t max_hits = 8;
};

struct Found {
    std::vector<std::string> paths;  // "+0x270>+0x2b8>+0x40>+0x18": offsets read, '>' a pointer followed
    std::vector<std::vector<std::uint64_t>> offsets;  // the same paths as offsets (phase 1: FindSlot)
    std::size_t blocks = 0;          // blocks read
    bool budget = false;             // stopped at max_blocks (paths may be missing)
};

inline std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "+%#llx", static_cast<unsigned long long>(v));
    return buf;
}

// Every pointer path from `root` to the u64 `target` within `limits`, breadth first (shortest paths first).
// `read(address, out, size)` reads guest memory, false when it cannot.
template <typename Read>
Found FindPaths(Read&& read, std::uint64_t root, std::uint64_t target, const Limits& limits = {}) {
    struct Node {
        std::uint64_t address;
        std::size_t depth;
        std::string path;
        std::vector<std::uint64_t> offsets;
    };
    Found found;
    std::deque<Node> queue{{root, 0, "", {}}};
    std::unordered_set<std::uint64_t> visited{root};
    std::vector<std::uint64_t> block;
    while (!queue.empty() && found.paths.size() < limits.max_hits) {
        if (found.blocks >= limits.max_blocks) {
            found.budget = true;
            break;
        }
        Node n = std::move(queue.front());
        queue.pop_front();
        const std::size_t bytes = limits.bytes[n.depth < 5 ? n.depth : 4];
        block.assign(bytes / 8, 0);
        if (!read(n.address, block.data(), bytes)) continue;
        ++found.blocks;
        for (std::size_t i = 0; i < block.size() && found.paths.size() < limits.max_hits; ++i) {
            const std::uint64_t v = block[i];
            const std::uint64_t off = i * 8;
            if (v == target) {
                found.paths.push_back(n.path + Hex(off));
                found.offsets.push_back(n.offsets);
                found.offsets.back().push_back(off);
                continue;
            }
            if (n.depth >= limits.max_depth || v < 0x10000 || (v & 7) != 0) continue;
            if (n.depth == 0 && off != limits.follow_at_root) continue;
            if (!visited.insert(v).second) continue;
            std::vector<std::uint64_t> next = n.offsets;
            next.push_back(off);
            queue.push_back({v, n.depth + 1, n.path + Hex(off) + ">", std::move(next)});
        }
    }
    return found;
}

// The probe's line for one child, as the design names it: child <name> of <maker>#<id> holder <name> item <slot>
// state <s>. The maker id is its placement hash (the same in every game for a placed maker) and its address; the
// slot is the path where the maker keeps the child (the same path in both games = the same item).
inline std::string Line(std::string_view child, std::uint64_t child_at, std::string_view maker, std::uint64_t maker_hash,
                        std::uint64_t maker_at, const Holder& h, const Found& slot, const Found& back, std::uint32_t state,
                        long long after_maker_ms) {
    std::string s = "child " + std::string(child);
    char buf[160];
    std::snprintf(buf, sizeof(buf), " %#llx of %.*s#%#llx %#llx holder %.*s (%#010x, max %u%s) item ",
                  static_cast<unsigned long long>(child_at), static_cast<int>(maker.size()), maker.data(),
                  static_cast<unsigned long long>(maker_hash), static_cast<unsigned long long>(maker_at),
                  static_cast<int>(h.holder.size()), h.holder.data(), h.hash, static_cast<unsigned>(h.max),
                  h.recreate ? ", recreate" : "");
    s += buf;
    auto paths = [&s](const Found& f) {
        if (f.paths.empty()) {
            s += "none";
        } else {
            for (std::size_t i = 0; i < f.paths.size(); ++i) s += (i ? "," : "") + f.paths[i];
        }
        if (f.budget) s += "(budget)";
    };
    paths(slot);
    s += " back ";
    paths(back);
    std::snprintf(buf, sizeof(buf), " state %u after maker %lld ms", static_cast<unsigned>(state), after_maker_ms);
    s += buf;
    return s;
}

// fix-phantom-ganon-nonowner-0152: a child's slot, read from the maker's own ActorHolder component as the game's getter
// main+0x2db7f60 reads it: a table of the maker's holders keyed by the holder's name hash, each with its list of slots.
// The item is the place in that list, the same in every game. (Before, the first pointer path to the child was taken
// for the slot: any other link the maker keeps to it could come first, so two games named one child by two items and
// the copy maker's own child was deleted.)
namespace holder {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponent = 0x110;  // in the component table: ActorHolder
inline constexpr std::uint64_t kEntries = 0x28;     // in ActorHolder: the holders, kEntrySize each
inline constexpr std::uint64_t kCapacity = 0x34;    // u32 (open addressing from hash % capacity, hash 0: free)
inline constexpr std::uint64_t kEntrySize = 0x20;   // +0 u32 name hash, +0x10 s32 slots, +0x18 the slot pointers
inline constexpr std::uint64_t kSlotRequest = 0x18;     // in a slot: its running create request (0: none)
inline constexpr std::uint64_t kSlotRecord = 0x30;      // the slot's actor link (main+0x379ca0): the actor's record
inline constexpr std::uint64_t kSlotGeneration = 0x38;  // u32, -1: linked to nobody
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::uint64_t kRecordGeneration = 0x48;  // u32
inline constexpr std::uint32_t kMaxHolders = 64;          // more is no holder table
inline constexpr std::int32_t kMaxSlots = 255;            // the wire's item is a u8
}  // namespace holder

struct SlotRead {
    std::optional<std::uint8_t> item;  // the slot that is linked to the child
    bool pending = false;              // not found, and a slot of this holder still waits for the actor it asked for
};

template <typename Read>
SlotRead FindSlot(Read&& read, std::uint64_t maker, std::uint64_t child, std::uint32_t holder_hash) {
    namespace h = holder;
    SlotRead out;
    const auto ptr = [&read](std::uint64_t at) {
        std::uint64_t v = 0;
        return read(at, &v, sizeof(v)) && v >= 0x10000 && (v & 7) == 0 ? v : std::uint64_t{0};
    };
    const auto word = [&read](std::uint64_t at, std::uint32_t fallback) {
        std::uint32_t v = 0;
        return read(at, &v, sizeof(v)) ? v : fallback;
    };
    if (child == 0 || holder_hash == 0) return out;
    const std::uint64_t components = ptr(maker + h::kActorComponents);
    const std::uint64_t component = components != 0 ? ptr(components + h::kComponent) : 0;
    const std::uint64_t entries = component != 0 ? ptr(component + h::kEntries) : 0;
    const std::uint32_t capacity = component != 0 ? word(component + h::kCapacity, 0) : 0;
    if (entries == 0 || capacity == 0 || capacity > h::kMaxHolders) return out;
    for (std::uint32_t n = 0; n < capacity; ++n) {
        const std::uint64_t entry = entries + ((holder_hash % capacity + n) % capacity) * h::kEntrySize;
        const std::uint32_t hash = word(entry, 0);
        if (hash == 0) return out;  // a free place ends the search, as in the game's
        if (hash != holder_hash) continue;
        const auto count = static_cast<std::int32_t>(word(entry + 0x10, 0));
        const std::uint64_t slots = ptr(entry + 0x18);
        if (slots == 0 || count > h::kMaxSlots) return out;
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uint64_t slot = ptr(slots + static_cast<std::uint64_t>(i) * 8);
            if (slot == 0) continue;
            const std::uint32_t generation = word(slot + h::kSlotGeneration, ~0u);
            if (generation == ~0u) {
                out.pending = out.pending || ptr(slot + h::kSlotRequest) != 0;
                continue;
            }
            const std::uint64_t record = ptr(slot + h::kSlotRecord);
            if (record != 0 && word(record + h::kRecordGeneration, ~0u) == generation &&
                ptr(record + h::kRecordActor) == child) {
                return {static_cast<std::uint8_t>(i), false};
            }
        }
        return out;
    }
    return out;
}

}  // namespace CoopChildProbe
