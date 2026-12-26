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

// Barinade's parts, which each game's own boss makes once as she loads: every game has the same ones, so they are named by one rule
// everywhere, never by a slot, never stopped and never made by name: her arms and jellyfish by their item in her holder, as
// the game itself answers it (CoopArmCut::Namer; NEXT2-342: their place when first seen names others on a return), her one
// Attention by its order in the scene (SceneSpawnId).
// The slot is a guess that comes and goes for them: Barinade's jellyfish (JellyfishFirst, max 5) were "found" in three
// blocks at items 8, 8 and 24, and one arm of three on the first visit, none on the next. The arm had a made id in
// one game and an order id in the other, so a player who came back never heard that it was cut (NEXT2-188).
// Barinade only: other bosses' parts made at load keep their slots until a game run shows the same fault there.
// Not here either: what a boss makes during the fight (eggs, bubbles, decoys: her owner's only), King Dodongo's roll centre
// (made anew for each roll: its number would count the rolls a game has seen, so a player who joins or comes back
// would have another), and Morpha's tentacle, which has a rule of its own (a refused one is put to sleep).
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

// design-child-ids-0142 phase 1: a child's slot in its maker. `prefix` is the pointer path from the maker to the
// block that holds the child's handle (each offset read as a pointer and followed), `item` the handle's word in that
// block. Guess (until the phase 0 lines of two games are compared): the first (shortest) path the search finds is the
// holder's slot, and it is the same in every game for the same child place (design N1, N2).
struct SlotRead {
    std::vector<std::uint64_t> prefix;
    std::uint8_t item = 0;
};

// The block `prefix` leads to from `maker` (0: a read failed or a word is no pointer).
template <typename Read>
std::uint64_t FollowPrefix(Read&& read, std::uint64_t maker, const std::vector<std::uint64_t>& prefix) {
    std::uint64_t at = maker;
    for (const std::uint64_t off : prefix) {
        std::uint64_t next = 0;
        if (!read(at + off, &next, sizeof(next)) || next < 0x10000 || (next & 7) != 0) return 0;
        at = next;
    }
    return at;
}

// The child's slot: first through `learned` (the prefix found for this maker kind and holder before: one block read),
// else by a bounded search (FindPaths, the first path). nullopt: not in this maker's memory within the budget.
template <typename Read>
std::optional<SlotRead> FindSlot(Read&& read, std::uint64_t maker, std::uint64_t child,
                                 const std::vector<std::uint64_t>* learned, const Limits& limits) {
    if (learned != nullptr) {
        const std::size_t depth = learned->size();
        const std::uint64_t block = FollowPrefix(read, maker, *learned);
        const std::size_t bytes = limits.bytes[depth < 5 ? depth : 4];
        std::vector<std::uint64_t> words(bytes / 8, 0);
        if (block != 0 && read(block, words.data(), bytes)) {
            for (std::size_t i = 0; i < words.size() && i < 256; ++i) {
                if (words[i] == child) return SlotRead{*learned, static_cast<std::uint8_t>(i)};
            }
        }
    }
    const Found f = FindPaths(read, maker, child, limits);
    for (const auto& offsets : f.offsets) {
        if (offsets.empty() || offsets.back() / 8 > 255) continue;
        SlotRead s;
        s.prefix.assign(offsets.begin(), offsets.end() - 1);
        s.item = static_cast<std::uint8_t>(offsets.back() / 8);
        return s;
    }
    return std::nullopt;
}

// The search budget for the live slot read (once per child life, only while sharing): smaller than the probe's.
inline Limits SlotLimits() {
    Limits l;
    l.max_blocks = 6000;
    l.max_hits = 1;
    return l;
}

}  // namespace CoopChildProbe
