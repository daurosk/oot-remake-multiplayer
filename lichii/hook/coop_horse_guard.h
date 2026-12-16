// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-epona-native-seat-0144 Phase 2 (coord reports/design-epona-native-seat-0144.md, guard layer (b)): another
// player's horse copy is the game's own Animal_Epona_Adult (coop_ride.h; on unless LICHII_COOP_HORSE_SEAT=0). Its brain is held,
// so no horse AI node runs on it; this guard makes sure the three game functions that would make a horse ours return at
// once for a copy, whoever calls them:
//   main+0x329f0c0 (mgr, x1 horse, flag)  last ridden: links x1 at OwnedHorseMgr+0xa0 (main+0x2bc440 at 0x329f0f8);
//                                         callers 0x28e5280 (OneShotHorseSetLastRiddenAnimal), 0x26fdbb4/0x26fddc0,
//                                         0x2b23408/538/6d0/9f4
//   main+0x329d500 (mgr, x1 horse)        ExecuteHorseCopyAndRegisterOwnedHorse's copy (sole caller 0x26fd8e8)
//   main+0x2e3d170 (x0 part, [x0+0x18])   OneShotHorseRegisterOwnedHorse's register into the owned list (sole caller
//                                         0x28e3c00, x0 = main+0x2c1d690's answer; [x0+0x18] the actor, as
//                                         main+0x2e3d2b0 reads it)
// The emulator: each first word becomes `b` to the cave (coop_horse_guard.s at kCaveOffset), which reads the table the
// ride module writes at kTableOffset (CoopRide's copies, Table below). Hookshot: the game patch's wraps
// (hookshot/patches 0095, ids HOS_COOP_WRAP_HORSE_*), answered by the module from CoopRide::IsCopyHorse. Solo and
// co-op with no copy: the table is empty, every call goes on as shipped. No emulator code here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace CoopHorseGuard {

// The cave and its table, after the pause counters' ring pointer (coop_counters.h, main+0x3c46780) and before rodata
// (CoopSvc::kCaveEnd); zero in the game as shipped.
inline constexpr std::uint64_t kCaveOffset = 0x3c46800;
inline constexpr std::uint64_t kTableOffset = 0x3c46900;
inline constexpr std::size_t kMaxHorses = 8;  // one per riding remote (<= 4) with room
inline constexpr std::size_t kTableSize = 8 + 8 * kMaxHorses;

struct Entry {
    std::uint64_t offset;    // the game function's first word
    std::uint32_t original;  // as shipped (build e0f3ccfaf50065ae)
    std::uint64_t cave;      // its entry in the cave
    const char* what;
};
inline constexpr std::array<Entry, 3> kEntries{
    Entry{0x329f0c0, 0xd503237f, kCaveOffset + 0x00, "last ridden (main+0x329f0c0)"},              // pacibsp
    Entry{0x329d500, 0xb4000ea1, kCaveOffset + 0x40, "copy and register owned (main+0x329d500)"},  // cbz x1, 0x329d6d4
    Entry{0x2e3d170, 0xd503237f, kCaveOffset + 0x80, "register owned (main+0x2e3d170)"},           // pacibsp
};

// `b <cave entry>` at the function's first word.
constexpr std::uint32_t HookWord(const Entry& e) {
    return 0x14000000u | static_cast<std::uint32_t>(((e.cave - e.offset) >> 2) & 0x3ffffff);
}

// coop_horse_guard.s, assembled at kCaveOffset (guard_table = kTableOffset).
inline constexpr std::array<std::uint8_t, 184> kCave{
    0xe9, 0x03, 0x01, 0xaa, 0x1f, 0x20, 0x03, 0xd5, 0xca, 0x07, 0x00, 0x10, 0x4b, 0x01,
    0x40, 0xb9, 0x4c, 0x21, 0x00, 0x91, 0xeb, 0x00, 0x00, 0x34, 0x8d, 0x85, 0x40, 0xf8,
    0xbf, 0x01, 0x09, 0xeb, 0x60, 0x00, 0x00, 0x54, 0x6b, 0x05, 0x00, 0x51, 0xfb, 0xff,
    0xff, 0x17, 0xc0, 0x03, 0x5f, 0xd6, 0x7f, 0x23, 0x03, 0xd5, 0x24, 0x62, 0xd9, 0x17,
    0x1f, 0x20, 0x03, 0xd5, 0x1f, 0x20, 0x03, 0xd5, 0xe9, 0x03, 0x01, 0xaa, 0x1f, 0x20,
    0x03, 0xd5, 0xca, 0x05, 0x00, 0x10, 0x4b, 0x01, 0x40, 0xb9, 0x4c, 0x21, 0x00, 0x91,
    0xcb, 0x00, 0x00, 0x34, 0x8d, 0x85, 0x40, 0xf8, 0xbf, 0x01, 0x09, 0xeb, 0xa0, 0x00,
    0x00, 0x54, 0x6b, 0x05, 0x00, 0x51, 0xfb, 0xff, 0xff, 0x17, 0x41, 0x00, 0x00, 0xb4,
    0x25, 0x5b, 0xd9, 0x17, 0xc0, 0x03, 0x5f, 0xd6, 0x1f, 0x20, 0x03, 0xd5, 0x1f, 0x20,
    0x03, 0xd5, 0x09, 0x0c, 0x40, 0xf9, 0x1f, 0x20, 0x03, 0xd5, 0xca, 0x03, 0x00, 0x10,
    0x4b, 0x01, 0x40, 0xb9, 0x4c, 0x21, 0x00, 0x91, 0xeb, 0x00, 0x00, 0x34, 0x8d, 0x85,
    0x40, 0xf8, 0xbf, 0x01, 0x09, 0xeb, 0x60, 0x00, 0x00, 0x54, 0x6b, 0x05, 0x00, 0x51,
    0xfb, 0xff, 0xff, 0x17, 0xc0, 0x03, 0x5f, 0xd6, 0x7f, 0x23, 0x03, 0xd5, 0x30, 0xda,
    0xc7, 0x17,
};

// The table the cave reads, for these horse actors (0 entries and those past kMaxHorses left out).
inline std::array<std::uint8_t, kTableSize> Table(const std::vector<std::uint64_t>& horses) {
    std::array<std::uint8_t, kTableSize> out{};
    std::uint32_t count = 0;
    for (const std::uint64_t h : horses) {
        if (h == 0 || count >= kMaxHorses) {
            continue;
        }
        std::memcpy(out.data() + 8 + 8 * count, &h, 8);
        ++count;
    }
    std::memcpy(out.data(), &count, 4);
    return out;
}

} // namespace CoopHorseGuard
