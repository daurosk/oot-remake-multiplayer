// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band in the game (coop_rogue_fx.h; design-element-fx-0152 phase 2, dev only): our drawn sword and locked
// foe read, the bands' calls made by a caller of their own (CoopCallerOrders::kRogueFx). Nothing is registered and
// nothing runs until the first /rogue fx; solo or in a session alike, and nothing of it is sent.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace CoopRogueFxGame {

// The chat's /rogue fx <element> (the caller checks the dev switch): the answer; nothing: not this command.
std::optional<std::string> OnChat(std::string_view text);

// The present thread, every frame: the game's base (0: none), its scene, an event or a menu on. One load while unused.
void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu);

}  // namespace CoopRogueFxGame
