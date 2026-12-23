// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains, the side pick and the rounds on the network (coop_hv_side.h has the rules): `/side` sends
// SIDE_PICK (580), the host's `/round start` and `/round stop` send ROUND_STATE (584); the server's SIDE_STATE and
// ROUND_STATE come back as chat lines and as this game's side for the menu (Game rules > Game modes, Your side).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/modes.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopHvSideGame {

// A chat line: true when it was `/side` or `/round` (handled here; its answer shows as a chat line). Any thread.
bool OnChat(std::string_view text, coop::host::Session& session);
// The connection's events (the network thread).
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
// The lines to show since the last call. Any thread.
std::vector<std::string> TakeLines();
// The side that counts in the game now (everyone a Hero until the host's Start: Down but not out, the difficulty and
// the takes run as plain co-op while the mode is only staged), and whether a round runs. Any thread.
coop::protocol::HvSide MySide();
coop::protocol::HvSide SideOf(std::uint8_t player);
// The side as picked, staged or started, as the server last said: the setup page and the setup line only.
coop::protocol::HvSide MyPick();
coop::protocol::HvSide PickOf(std::uint8_t player);
bool RoundRunning();
// `line` (its English) is a win or loss of Heroes vs Villains and "Banners and fanfares" is off: the chat's history
// only, not the banner. Any thread.
bool BannerOff(std::string_view line);
// The mode is in force and no round runs (Open world, or between rounds). Any thread.
bool FreePlay();
// This game saw the last boss beaten (CoopNgPlus::TakeBeaten): told to the server in an Open world match, which tells
// everyone once. The hook's thread.
void GameBeaten(coop::host::Session& session);
// Tests only (OOT_COOP_TEST=1 and OOT_COOP_TEST_HV_BEAT=1): true once, 15 seconds into an Open world match.
bool TestBeat();
// The respawns or lives a player has left, or this game's own (CoopHvSide::Book::Left). Any thread.
std::uint8_t RespawnsLeft(std::uint8_t player);
std::uint8_t MyRespawnsLeft();
// Of `players`, the Heroes (CoopHvSide::Book::Heroes). Any thread.
std::size_t Heroes(std::size_t players);

// Whether this game shows `player`'s name tag (CoopHvSide::TagShown). Any thread.
bool TagShown(std::uint8_t player);
// The same for the maps' marks (CoopHvSide::MapShown).
bool MapShown(std::uint8_t player);

}  // namespace CoopHvSideGame
