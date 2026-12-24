// SPDX-License-Identifier: GPL-3.0-or-later
// Morpha's ride records (NEXT2-158 step 3: she stopped for good when another player's game took her over between two
// attacks). Her actor holds a native block, "DungeonBossMorphaCustom" on its blackboard: 16 records, one per tentacle.
// What the game does with them (build e0f3ccfaf50065ae):
// - her attack (action verb 112) flags the tentacle she goes into: OneShotMorphaSetRideIndex, main+0x28f2800;
// - that tentacle's messages set its record's state (2: ready to be ridden): ExecuteMorphaMetaAI, main+0x2739000;
// - her brain picks 'RideTentacle' (verb 24) while ANY record is flagged and ANY has state 2:
//   SelectorMorphaBattleFeeling, main+0x2b2aaa0;
// - the ride starts only when one record is flagged AND has state 2, and is given up only when none is flagged:
//   QueryMorphaIsRideOn, main+0x2a67180. Flagged with no state 2 of its own, she turns in the water for good;
// - only the ride's own end clears the flags (ExecuteMorphaTentacleRideMove's leave, main+0x274e670), or a tentacle
//   that went to sleep (ExecuteMorphaMetaAI, main+0x2738cf0: one that is gone is passed over, its record stays).
// A copy runs her attack's body, so it flags a tentacle; the ride and its end ran in the old owner's game. Made ours,
// those records name a ride that never ends. No emulator code: tested in tests/lichii/boss_native_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop_puppet.h"

namespace CoopMorphaRide {

inline constexpr std::string_view kMorpha = "Enemy_DungeonBoss_Morpha";
inline constexpr std::string_view kBlockName = "DungeonBossMorphaCustom";
inline constexpr std::int32_t kRideVerb = 24;  // her action verb 'ride' (her LandBattle's RideTentacle branch)

namespace addr {
// An actor's blackboard: [[[actor + 0x270]] + 0x10] (main+0xd6d110, as coop_brain_state.h).
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kHolderBlackboard = 0x10;
// Its group of native blocks: name count (s32), names, block count (s32), blocks (main+0x2681d60).
inline constexpr std::uint64_t kBlockNameCount = 0x908;
inline constexpr std::uint64_t kBlockNames = 0x910;
inline constexpr std::uint64_t kBlockCount = 0x918;
inline constexpr std::uint64_t kBlocks = 0x920;
inline constexpr std::int32_t kMaxBlocks = 64;  // more: a wrong pointer
// A record in the block: its state before (s32), its state (s32), ridden (one byte).
inline constexpr std::uint64_t kRecords = 0x8;
inline constexpr std::uint64_t kRecordSize = 0x18;
inline constexpr std::uint64_t kLastState = 0x0;
inline constexpr std::uint64_t kState = 0x4;
inline constexpr std::uint64_t kRidden = 0x8;
}  // namespace addr

inline constexpr std::size_t kTentacles = 16;
inline constexpr std::int32_t kReady = 2;  // a record's state: its tentacle can be ridden

struct Record {
    std::int32_t state = 0;
    bool ridden = false;
};
using Records = std::array<Record, kTentacles>;

inline bool Flagged(const Records& r) {
    for (const Record& x : r) {
        if (x.ridden) {
            return true;
        }
    }
    return false;
}

// The game's IsRide: a flagged tentacle that is ready.
inline bool CanRide(const Records& r) {
    for (const Record& x : r) {
        if (x.ridden && x.state == kReady) {
            return true;
        }
    }
    return false;
}

// Made ours: the records stay only for a ride her old owner was in (its verb 24) that can go on here.
inline bool KeepAtTakeover(const Records& r, std::optional<std::int32_t> owner_verb) {
    return owner_verb == kRideVerb && CanRide(r);
}

// The address of the actor's native block of this name (hers), none when not read.
inline std::optional<std::uint64_t> Find(CoopPuppet::Guest& guest, std::uint64_t actor,
                                         std::string_view block_name = kBlockName) {
    const auto pointer = [&guest](std::uint64_t at) {
        std::uint64_t v = 0;
        return guest.Read(at, &v, sizeof v) && v != ~std::uint64_t{0} ? v : std::uint64_t{0};
    };
    const std::uint64_t components = actor != 0 ? pointer(actor + addr::kActorComponents) : 0;
    const std::uint64_t holder = components != 0 ? pointer(components) : 0;
    const std::uint64_t board = holder != 0 ? pointer(holder + addr::kHolderBlackboard) : 0;
    if (board == 0) {
        return std::nullopt;
    }
    std::int32_t names = 0;
    std::int32_t blocks = 0;
    if (!guest.Read(board + addr::kBlockNameCount, &names, sizeof names) ||
        !guest.Read(board + addr::kBlockCount, &blocks, sizeof blocks) || names <= 0 || names > addr::kMaxBlocks) {
        return std::nullopt;
    }
    const std::uint64_t name_list = pointer(board + addr::kBlockNames);
    const std::uint64_t block_list = pointer(board + addr::kBlocks);
    if (name_list == 0 || block_list == 0) {
        return std::nullopt;
    }
    for (std::int32_t i = 0; i < names && i < blocks; ++i) {
        const std::uint64_t name = pointer(name_list + 8 * static_cast<std::uint64_t>(i));
        std::string text(block_name.size() + 1, '\0');
        if (name != 0 && guest.Read(name, text.data(), text.size()) && text.back() == '\0' &&
            std::string_view(text.data(), block_name.size()) == block_name) {
            const std::uint64_t block = pointer(block_list + 8 * static_cast<std::uint64_t>(i));
            return block != 0 ? std::optional(block) : std::nullopt;
        }
    }
    return std::nullopt;
}

inline std::optional<Records> Read(CoopPuppet::Guest& guest, std::uint64_t block) {
    Records out;
    for (std::size_t i = 0; i < kTentacles; ++i) {
        const std::uint64_t at = block + addr::kRecords + addr::kRecordSize * i;
        std::uint8_t ridden = 0;
        if (!guest.Read(at + addr::kState, &out[i].state, sizeof out[i].state) ||
            !guest.Read(at + addr::kRidden, &ridden, sizeof ridden)) {
            return std::nullopt;
        }
        out[i].ridden = ridden != 0;
    }
    return out;
}

// Every record as the game leaves one whose tentacle sleeps (main+0x2738cf0): it gives a tentacle that is up its first
// state again in the next frame.
inline bool Clear(CoopPuppet::Guest& guest, std::uint64_t block) {
    bool ok = true;
    for (std::size_t i = 0; i < kTentacles; ++i) {
        const std::uint64_t at = block + addr::kRecords + addr::kRecordSize * i;
        const std::int32_t none = 0;
        const std::uint8_t off = 0;
        ok = guest.Write(at + addr::kRidden, &off, sizeof off) && ok;
        ok = guest.Write(at + addr::kState, &none, sizeof none) && ok;
        ok = guest.Write(at + addr::kLastState, &none, sizeof none) && ok;
    }
    return ok;
}

// For the log: "0:2r 3:1" (tentacle : state, r ridden), "none" when all are empty.
inline std::string Text(const Records& r) {
    std::string out;
    for (std::size_t i = 0; i < kTentacles; ++i) {
        if (r[i].state != 0 || r[i].ridden) {
            out += (out.empty() ? "" : " ") + std::to_string(i) + ":" + std::to_string(r[i].state) +
                   (r[i].ridden ? "r" : "");
        }
    }
    return out.empty() ? "none" : out;
}

}  // namespace CoopMorphaRide
