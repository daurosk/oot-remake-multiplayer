// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dungeon report card on screen (lichii/hook/coop_dungeon_card.h): the Trial's result card (GameOver card in our
// pack, CoopRogueResult_00), held back while something else is on screen, closed by A or after ten seconds.
#pragma once

#include <cstdint>
#include <string_view>

#include "coop_native_ui.h"

namespace CoopDungeonCardGame {

// The native step. `solo`: no session, no card. True: a screen was made or unloaded (the heap line is wanted).
bool Step(CoopNativeUi::Game& game, std::uint64_t now_ms, std::string_view build, bool solo);
// The card's screen while it is open, else 0 (what stands behind it is hidden: coop_card_cover.h).
std::uint64_t OpenScreen();
// The card has the pad: its presses are its own, never a revive or the swap strip's (as CoopRogueLevels::PageOpen).
// The pad's thread; no card: false in its first line.
bool PageOpen() noexcept;
// The pad while the card is up (A closes it). `menu_up`: the game's menu has the pad.
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms, bool menu_up) noexcept;

}  // namespace CoopDungeonCardGame
