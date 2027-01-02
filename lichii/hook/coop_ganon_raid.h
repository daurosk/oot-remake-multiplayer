// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon as a raid boss: every number that grows with the players, in one place (docs/boss-multiplayer.md, "More hits
// with more players"). Only in a multiplayer fight; alone the fight is the game's own.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace CoopGanonRaid {

struct Row {
    std::uint16_t life_pct = 100;  // his life counts as this percent, on top of what Difficulty makes of it
    std::int32_t open_life = 10;   // one opening of his tail takes at most this much of it (of 36)
    std::uint16_t late_pct = 100;  // the same percent for his second body (18 life, hurt in his last stage only)
};
// 2 players to 16. In all, on Normal: 265 / 360 / 425 / 780 / 1600% with 2 / 3 / 4 / 8 / 16 players, his last stage 400 /
// 540 / 640 / 1040 / 1600%. Reckoned so that a group that hits well takes one share in a 7 s opening: 4 downs with 2 to 4
// players, 5 with 5 to 8, 6 with more, then kLateDowns in his last stage. A slower group needs more.
inline constexpr std::array<Row, 15> kRows{{{166, 9, 250}, {164, 9, 245}, {158, 9, 237}, {161, 8, 231}, {163, 8, 227},
                                            {165, 8, 224}, {166, 8, 221}, {170, 6, 213}, {173, 6, 207}, {175, 6, 202},
                                            {178, 6, 197}, {179, 6, 193}, {181, 6, 190}, {187, 6, 191}, {200, 6, 200}}};
// His last stage: this many downs for every group, each at most a third of his 18 life (coop_boss_down.h kRest).
inline constexpr std::int32_t kLateDowns = 3;
inline constexpr std::int32_t kLateShare = 6;
// The life of each of his arms in percent of the game's (12), 2 players to 16: everybody's hits count on them, and the
// second one has to fall within CoopGanonArms::kWindowMs of the first. Reckoned, not measured.
inline constexpr std::array<std::uint16_t, 15> kArmPct{200, 265, 330, 385, 440, 495, 550, 595,
                                                       640, 685, 730, 775, 820, 860, 900};
constexpr std::uint16_t ArmPct(unsigned players) {
    return players < 2 ? 100 : kArmPct[std::min<std::size_t>(players - 2, kArmPct.size() - 1)];
}
// Every opening of the fight, for every group: then he gets up.
inline constexpr std::uint64_t kOpenMs = 7'000;

// The row for `players` in his fight; fewer than 2: the game's own life.
constexpr Row For(unsigned players) {
    return players < 2 ? Row{} : kRows[std::min<std::size_t>(players - 2, kRows.size() - 1)];
}
// The players the fight counts for: all of them, or with "Scale with players" off at most 2.
constexpr unsigned Counted(unsigned players, bool scales) { return scales ? players : std::min(players, 2u); }

// The extra percent of one of his two bodies.
inline std::uint16_t LifePct(unsigned players, bool second) {
    const Row row = For(players);
    return second ? row.late_pct : row.life_pct;
}

// The players his fight counts for now (0: none); the object walk writes it.
inline std::atomic<unsigned>& ThePlayers() {
    static std::atomic<unsigned> players{0};
    return players;
}

}  // namespace CoopGanonRaid
