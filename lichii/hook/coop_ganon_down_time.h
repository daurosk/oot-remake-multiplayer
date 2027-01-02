// SPDX-License-Identifier: GPL-3.0-or-later
//
// How long Ganon lies after a light arrow in his first stage (raid). The game's own: 6 s without a hit, but only 2 to 4 s
// after the first one. In a multiplayer fight an opening is 7 s, so he has to lie that long: the times are written into
// his own parameters before he goes down (his action copies them as the down begins) and put back after the fight.
//
// Read from the game's code: the node QueryBossCommonGetChanceTimeParam (main+0x29cd100) finds the object by its class
// hash in the same list as MovementParam (coop_gohma_brood.h), then the entry by its name's hash in a tree.
// Pure: tested in tests/lichii/ganon_final_test.cpp.
#pragma once

#include <array>
#include <cstdint>

#include "coop_ganon_raid.h"
#include "coop_gohma_brood.h"

namespace CoopGanonDownTime {

using Read = CoopGohmaBrood::Read;
using Write = CoopGohmaBrood::Write;

namespace addr {
inline constexpr std::uint32_t kBossCommonHash = 0x2b1ba019;    // game__enemy__DungeonBossCommonParam
inline constexpr std::uint64_t kBossCommonVtable = 0x4b57e90;   // main+
inline constexpr std::uint64_t kTimes = 0x38, kTimesSet = 0xb3;  // ChanceTimeParameters: a tree of named entries
inline constexpr std::uint64_t kTreeRoot = 0x08;                // tree: its first node
inline constexpr std::uint64_t kNodeLess = 0x00, kNodeMore = 0x08, kNodeHash = 0x18, kNodeEntry = 0x28;
inline constexpr std::uint64_t kLightArrowHash = 0xb08300b7fe9baf73;  // "LightArrowChanceTime" (Murmur2, 64 bits)
// An entry's times, f32 in frames of 1/30 s, each with a "set" byte.
inline constexpr std::uint64_t kBefore = 0x44, kBeforeSet = 0x5a;  // ChanceTimeBeforeFirstDamage
inline constexpr std::uint64_t kAfter = 0x40, kAfterSet = 0x5b;    // ChanceTimeAfterFirstDamage
inline constexpr std::uint64_t kMore = 0x38, kMoreSet = 0x5c;      // AdditionalChanceTime
}  // namespace addr

struct Times {
    float before = 0, after = 0, more = 0;
    bool operator==(const Times&) const = default;
};
// At least a whole opening from any first hit in it. He is got up as it closes (coop_boss_tail.h): these only keep him
// from getting up before.
inline constexpr float kFrames = static_cast<float>(CoopGanonRaid::kOpenMs) * 30.0f / 1000.0f;
inline constexpr Times kRaid{kFrames, kFrames, 0.0f};

// The entry with his light-arrow times; 0: not found.
std::uint64_t EntryOf(std::uint64_t ganon, std::uint64_t main, const Read& read);

class Keeper {
public:
    enum class Did : std::uint8_t { nothing, set, not_found };
    // In a multiplayer fight, each walk. `was`: what the game had.
    Did Set(std::uint64_t ganon, std::uint64_t main, const Read& read, const Write& write);
    // Puts the game's own back while ours is still there. Whether it did.
    bool Restore(const Read& read, const Write& write);
    bool Any() const { return entry_ != 0; }
    const Times& Was() const { return was_; }

private:
    std::uint64_t entry_ = 0;
    std::uint64_t vtable_ = 0;  // the entry's first word: it is still the same object
    Times was_{};
    std::uint64_t missed_ = 0;  // this body has none: said once
};

}  // namespace CoopGanonDownTime
