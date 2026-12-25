// SPDX-License-Identifier: GPL-3.0-or-later
//
// What this game did itself, counted where it happens and taken by the dungeon report card
// (coop_dungeon_card.h) each frame. Header only, so the places that count link nothing.
#pragma once

#include <atomic>
#include <cstdint>

namespace CoopDeeds {

struct Counters {
    std::atomic<std::uint32_t> hits{0};     // our own Link's hits on enemies and bosses
    std::atomic<std::uint32_t> revives{0};  // teammates we got back up
    std::atomic<std::uint32_t> pots{0};     // pots broken here
    std::atomic<std::uint32_t> enemies{0};  // enemies seen die in this game
};

inline Counters& Tally() {
    static Counters c;
    return c;
}

}  // namespace CoopDeeds
