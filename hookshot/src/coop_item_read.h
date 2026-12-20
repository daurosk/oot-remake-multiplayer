// design-carry-slot P3b (coord reports/design-carry-slot-r2-0144-2.md Q2): another player's real Player's item state
// is theirs on my screen. Two pieces, both inside the game's own update of their real Player:
// - wrap 42 (patch 0066, hos_coop_item_step.h): the selected-item step is skipped for the actors we dress; before the
//   skip their item object takes THEIR item (PLAYER_EQUIP item, Director::ItemOf) with the item-object stores of the
//   game's own "set item" main+0x945fd0 (SetTheirs), so the game's main+0x30157a0 derives the item's code (+0x44)
//   from it the same frame. No piece changes: the Director still dresses (PLAYER_EQUIP held).
// - wrap 59 (patch 0098, hos_coop_item_read.h): the save's selected item read main+0x17b6e0, called while a copy
//   context note is open (another player's actor in its update): answered with their item (Answer).
// Plain functions over a reader/writer, so the tests run them on a fake guest.
#pragma once

#include <cstdint>
#include <optional>

namespace CoopItemRead {

// The item object (Player component +0x7c0; main+0x945fd0's x0, main e0f3ccfa):
inline constexpr std::uint64_t kItem = 0x10;        // s32 the current item
inline constexpr std::uint64_t kPrev = 0x0c;        // s32 the item before it (stored for kPrevMask items only)
inline constexpr std::uint64_t kCount = 0x3c;       // s32 -1, or for kCountMask items a count from the save (0x404b80)
inline constexpr std::uint64_t kPrevCount = 0x40;   // s32 the count before it (kCountMask items only)
inline constexpr std::uint64_t kActor = 0x110;      // its actor
// main+0x945fd0's two item sets (bit n = item n, items 0..0x32): 0x945fe4..0x94600c and 0x9460dc..0x9460ec / 0x94601c..
inline constexpr std::uint64_t kPrevMask = 0x5c0004007c0f1ull;
inline constexpr std::uint64_t kCountMask = 0x400000003c000ull;   // items 14..17 and 50
// Its two Player component stores (actor +0x270 component table, +0x358 the Player component): 0x9460c0, 0x9460c8.
inline constexpr std::uint64_t kActorTable = 0x270;
inline constexpr std::uint64_t kTablePlayer = 0x358;
inline constexpr std::uint64_t kPlayerClear = 0x1604;   // u64 0
inline constexpr std::uint64_t kPlayerBlend = 0x160c;   // f32 -1

inline constexpr bool In(std::int32_t item, std::uint64_t mask) {
    const auto u = static_cast<std::uint32_t>(item);
    return u <= 0x32 && ((std::uint64_t{1} << u) & mask) != 0;
}

// Their item object at `obj` takes `theirs` when it holds another item: main+0x945fd0's own stores, in its order. Not
// mirrored (they are game calls, not stores): its two animation variable sets through the AS (vtable +0x70; the
// design's NP: +0x44 comes from +0x10) and, for a kCountMask item, the count it asks OUR save for (main+0x404b80):
// +0x3c is left as it is then. Returns true when it stored. `read(address, T&)` / `write(address, const T&)`.
template <class Read, class Write>
bool SetTheirs(Read&& read, Write&& write, std::uint64_t obj, std::int32_t theirs) {
    std::int32_t old = 0;
    if (obj == 0 || !read(obj + kItem, old) || old == theirs) return false;
    if (In(old, kPrevMask)) {
        write(obj + kPrev, old);
        std::int32_t count = 0;
        if (In(old, kCountMask) && read(obj + kCount, count)) write(obj + kPrevCount, count);
    }
    write(obj + kItem, theirs);
    if (!In(theirs, kCountMask)) write(obj + kCount, std::int32_t{-1});
    std::uint64_t actor = 0, table = 0, player = 0;
    if (read(obj + kActor, actor) && actor != 0 && read(actor + kActorTable, table) && table != 0 &&
        read(table + kTablePlayer, player) && player != 0) {
        write(player + kPlayerClear, std::uint64_t{0});
        write(player + kPlayerBlend, -1.0f);
    }
    return true;
}

// Wrap 59 at phase 0: the open note's actor (nullopt: no note on this context) and the Director's ItemOf. Their item
// in x0 (w0) and 1 (the game's read not run) only for another player's real Player whose item is known; else 0: the
// game's read (our Link, a local co-op seat, a puppet or donor, an older peer).
template <class ItemOf>
int Answer(std::optional<std::uint64_t> note_actor, ItemOf&& item_of, std::uint64_t* x) {
    if (!note_actor || *note_actor == 0) return 0;
    const std::optional<std::int32_t> item = item_of(*note_actor);
    if (!item) return 0;
    x[0] = static_cast<std::uint32_t>(*item);
    return 1;
}

}  // namespace CoopItemRead
