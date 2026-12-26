// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band in the game (coop_rogue_fx.h; design-element-fx-0152): our drawn sword and locked foe read, the bands'
// calls made by a caller of their own (CoopCallerOrders::kRogueFx). Phase 3, in a Trial: a swing with an element sword
// power, locked on an enemy in range, throws a wave; the power's own condition (its chance, its cooldown) is asked of that
// enemy when the wave arrives, and the other players see the wave (ROGUE_WAVE). Solo the same, nothing sent. Nothing is
// registered and nothing runs before the first such power, wave of another player or dev /rogue fx.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_rogue_fx.h"

namespace CoopRogueFxGame {

// The chat's /rogue fx <element> and /rogue fx burst <name> [count] (the caller checks the dev switch): the answer; nothing: not this command.
std::optional<std::string> OnChat(std::string_view text);

// One burst of the table (coop_rogue_bursts.h) at a foe's or Link's feet, `scale` times its size; any thread. A picture on
// this screen only: each game shows the others' bursts from what it knows itself. The very first one waits for Frame.
void Burst(CoopRogueFx::BurstId id, const CoopRogueFx::Vec3& at, float scale = 1.0f);

// Another player's wave (the network thread): flown here from the next frame.
void OnWave(const coop::protocol::RogueWave& wave);
// Our waves to send since the last call.
std::vector<coop::protocol::RogueWave> TakeWaves();

// The present thread, every frame: the game's base (0: none), its scene, an event or a menu on. A few loads while unused.
void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu,
           std::size_t players);

}  // namespace CoopRogueFxGame
