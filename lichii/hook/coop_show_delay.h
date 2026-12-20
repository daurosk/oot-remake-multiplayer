// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// How late each other player's game is drawn (player report #37), the same
// for everything that player sends: its puppet's place (coop/presence,
// show_delay.hpp, where the delay is figured from its samples' ages), its
// pose (CoopPose::Track) and the enemies it owns (CoopObjects::Sync). The
// puppets' Collect writes it every frame; the others read it. Before a
// player's first frame, or for player 0: the floor (FloorUs: 60 ms since
// interactions-smooth P6, LICHII_COOP_SHOW_DELAY_MS; coop/presence
// floor_from_ms), never under it.

#include <array>
#include <atomic>
#include <cstdint>

#include "coop/presence/show_delay.hpp"
#include "coop/protocol/messages/base.hpp"

namespace CoopShowDelay {

inline constexpr std::uint64_t kFloorUs = coop::presence::kLanFloorUs;  // the default floor (was 100'000)

// The floor in use: the session's Settings::show_delay_us (coop_hook sets both from LICHII_COOP_SHOW_DELAY_MS).
inline std::atomic<std::uint64_t>& FloorCell() {
    static std::atomic<std::uint64_t> floor{kFloorUs};
    return floor;
}
inline void SetFloor(std::uint64_t floor_us) { FloorCell().store(floor_us, std::memory_order_relaxed); }
inline std::uint64_t FloorUs() { return FloorCell().load(std::memory_order_relaxed); }

inline std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1>& Table() {
    static std::array<std::atomic<std::uint64_t>, coop::protocol::kMaxPlayers + 1> table{};
    return table;
}

inline void Set(std::uint8_t player, std::uint64_t delay_us) {
    if (player != 0 && player < Table().size()) {
        Table()[player].store(delay_us, std::memory_order_relaxed);
    }
}

inline std::uint64_t Us(std::uint8_t player) {
    const std::uint64_t floor = FloorUs();
    if (player == 0 || player >= Table().size()) return floor;
    const std::uint64_t d = Table()[player].load(std::memory_order_relaxed);
    return d < floor ? floor : d;
}

} // namespace CoopShowDelay
