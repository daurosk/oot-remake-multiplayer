// SPDX-License-Identifier: GPL-3.0-or-later
// The real second Player, the hook's side (docs/native-player.md; coop_native_input.h has the wire rules,
// coop_player_input.h the wraps, coop_native_player.h the probe).
//
// Only where the game has the Player's input wraps (Hookshot, patch 0017: SetWrapsPresent); never in the
// emulator. With LICHII_COOP_NATIVE_PLAYER on and the wraps there, each connected game sends its Link's input
// (PLAYER_INPUT) and gives each other player's real Player its own; the puppet planner makes a real Player only
// for a player Allowed() says yes to. A failure (Fail: a create that never came, a missing component, the game taking
// the copy for its player, the copy reading our pad, no setter for it) gives THAT player their plain puppet until our
// next zone load, up to CoopPuppet::kNativeStrikes failures of theirs a session (CoopPuppet::NativeFailed); the other
// players keep their real Players (fix-carry-refused-custom-models-0144).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "coop_player_input.h"

namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
class Client;
}  // namespace coop::net

namespace CoopNativePlayerGame {

// The switch (coop_puppet_config.cpp reads it the same way): on unless LICHII_COOP_NATIVE_PLAYER is 0/off
// (row 438, 0.13.2: carrying players needs it; 0.13.0/0.13.1 had it off, native-off-0130).
bool Switch();
// Hookshot at module start: whether the four input wraps (ids 16-19) are in this game.
void SetWrapsPresent(bool present);
// The switch on, the wraps there, and no failure in this session. Any thread.
bool On();
// Whether player `number`'s copy may be the real Player now (On() and that player not refused). Any thread.
bool Allowed(std::uint8_t number);
// The first failure of this session: every copy goes back to the plain puppet. Logged once. Any thread.
void Fail(std::uint8_t number, const std::string& why);
// The wraps' handler (ids 16-19; 19: a copy's controller asks get the game's still one). Returns 1 when the game's read must not run. Any game thread.
int Wrap(std::uint32_t id, int phase, std::uint64_t* x, const CoopPlayerInput::Guest& guest);
// Rows 368/369: a site of the Player's real pad read (patch 0017 r2, ids 20-23, CoopPlayerInput::Wraps::PadSite):
// x and v the guest registers; controller(k) the game's controller k (local co-op's extra players). Any game thread.
int PadSite(std::uint32_t id, std::uint64_t* x, CoopPlayerInput::Vregs v, const CoopPlayerInput::Guest& guest,
            const std::function<std::uint64_t(int)>& controller);
// Local co-op: the controller index an extra local player's Player reads (0: not one). Once, at the start.
void SetLocalPads(CoopPlayerInput::Wraps::PadOfFn of);
// Each frame with no session (LocalFrameOff), beside Frame: after a session ended our Link is the game's own one now
// (`link`, asked only while needed; 0 none), and the ended session's copies keep a still pad until the game has
// deleted them. Then, and in a game that never had a session, nothing.
void SoloFrame(const std::function<std::uint64_t()>& link);
// The session's events (network thread).
void OnEvent(const coop::net::Event& event);
// Once a present: sends our Link's input while connected, says which actor is each player's real Player.
// `session` null: not connected (nothing sent; a new session starts with no failure).
void Frame(coop::host::Session* session, std::uint64_t main_base);

}  // namespace CoopNativePlayerGame
