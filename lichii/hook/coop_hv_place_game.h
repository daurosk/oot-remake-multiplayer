// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup, Phase 2 in the game (coop_hv_place.h has the rules): the started setup's place move, by
// CoopTeleport::MapChange once per setup number, and which of the places this save has entered (the host's Place row
// and Start read it).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages.hpp"

namespace CoopHvPlaceGame {

// The network thread: the server's HV_SETUP; a new session (WELCOME) or a lost connection.
void OnSetup(const coop::protocol::HvSetup& s, bool host);
void OnWelcome();
void OnDisconnect();

// Present thread, the session's frame. `read_uint`: a UInt flag of our game by its hash (nothing: unreadable or no
// game); null when the game is not up.
using ReadUInt = std::function<std::optional<std::uint32_t>(std::uint32_t hash)>;
void Frame(const std::optional<coop::host::PlayerReading>& reading, const ReadUInt* read_uint, std::uint64_t now_ms);
// The host's round start held back: a started setup's place is not where this game's Link stands
// (CoopHvPlace::RoundOutsideLine); "" to send it. Any thread.
std::string RoundHeld();
// The chat lines since the last call. Any thread.
std::vector<std::string> TakeLines();

// Bit i: kHvPlaces[i] entered on this save (its EnteredFloorBit not 0); nothing while no save is in play. Any thread.
std::optional<std::uint16_t> Entered();
// The game's own name of each place (the pack's places.json), else the table's English name. Any thread.
std::array<std::string, coop::protocol::kHvPlaces.size()> Names();

}  // namespace CoopHvPlaceGame
