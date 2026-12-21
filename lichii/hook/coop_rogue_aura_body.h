// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-upgrade-aura-0144 P2: the upgrade looks on another player's body (pure; coop_rogue_aura.h's Keeper).
// Each body that shows a player here (their puppet, their real Player copy, their look donor) has its own Keeper, fed
// with that player's PLAYER_EQUIP component 20 `aura` bits while the body is shown within 30 m (0 otherwise: what
// plays is killed by our own handles). A start (emit) waits for the director's effect budget (shared with every
// body's relayed Link effects: never dropped, it is state); find / search / kill do not take from it. The cells of
// the calls (the asset, find's handle, the key's text, one handle a leaf) sit in the body's own block (Cells).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "coop_rogue_aura.h"

namespace CoopRogueAura {

// Where one body's calls keep their asset, find's handle, the key's text and each leaf's handle (block offsets).
struct Cells {
    std::uint64_t asset = 0;     // 8 bytes
    std::uint64_t find = 0x10;   // 0x10 bytes
    std::uint64_t text = 0x20;   // kCellsTextMax + 1 bytes
    std::uint64_t handles = 0x60;  // kLeavesMax handles of kCellsHandleSize bytes
};
inline constexpr std::size_t kCellsTextMax = 0x3f;   // (the longest leaf name, 蒸気_右足_立ち止まり, is 31 bytes)
inline constexpr std::uint64_t kCellsHandleSize = 0x10;
inline constexpr std::uint64_t kCellsBytes = 0x60 + kLeavesMax * kCellsHandleSize;  // from `asset` at the block start

// How many kinds a watcher draws on another player's body, lowest bits first (design P2 fallback: lowered if the
// starts starve the effect budget). The owner's own Link always shows all.
inline constexpr std::size_t kOthersShow = kKinds;

constexpr Kinds OthersShown(Kinds bits) {
    Kinds out = 0;
    std::size_t n = 0;
    for (std::size_t k = 0; k < kKinds && n < kOthersShow; ++k) {
        const Kinds b = static_cast<Kinds>(1u << k);
        if ((bits & b) != 0) {
            out = static_cast<Kinds>(out | b);
            ++n;
        }
    }
    return out;
}

// Once a frame for one body: the call to make now, or none. `want`: the kinds to show on it (0: not shown or too far:
// ours are killed). `user`: its effect user (0: none now). `take`: the effect budget, asked only for a start; a
// start it refuses waits for the next frame. A call Keeper::Done chained (search after find, emit after search) is
// made here on the next frame.
template <class TakeBudget>
std::optional<Op> BodyNext(Keeper& keeper, std::uint64_t now_ms, Kinds want, std::uint64_t user, TakeBudget&& take) {
    std::optional<Op> op = keeper.Step(now_ms, want, user, false);
    if (!op) {
        op = keeper.Pending();
    }
    if (!op) {
        return std::nullopt;
    }
    if (op->type == Op::Type::emit && !take(now_ms)) {
        return std::nullopt;  // (waits; the Keeper keeps it pending)
    }
    return op;
}

}  // namespace CoopRogueAura
