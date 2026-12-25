// SPDX-License-Identifier: GPL-3.0-or-later
//
// Player against player, the hook's side (coop_pvp.h has the rules;
// docs/play-online.md "PvP").
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/objects.hpp"
#include "coop/protocol/messages/world.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopPvp {

// Any thread (the chat box): true when `text` is /pvp, which is then done
// here and not sent as chat. Takes the session's network lock.
bool OnChat(std::string_view text, coop::host::Session& session);

// Network thread, from the session's on_event (the network lock is held):
// PVP_MODE, PVP_HIT and PVP_HURT; a new connection starts with PvP off.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// Present thread, from the grass sync: one sword swing of our own Link (the
// foliage cut it queued; coop_objects.cpp). Kept for the next Frame.
void OwnSwing(const coop::protocol::GrassCut& cut);

// Present thread, from the spawn sync: our own shot ended at `at` (an arrow
// or seed that hit something, a bomb that went off).
void OwnShot(coop::protocol::DamageCause cause, const coop::protocol::Vec3& at);

// Present thread, once per frame, after the objects and spawn syncs.
// `session` null when not connected.
void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us);

// Any thread: whether PvP hits run in this session: the server's PvP switch, or Heroes vs Villains on (HitsOn).
bool On();
// Any thread: the PvP switch alone (the server's PVP_MODE), for the host's PvP row.
bool SwitchOn();

// Present thread (both PvP glues): NoteHurt: our Link was hurt by a PvP hit at server time `server_us` (either path).
// Since row 388 it only closes the native gate (no hit is refused for it: no invincible frames in PvP).
void NoteHurt(std::uint64_t server_us);
std::uint64_t LastHurt();
// Any thread: a new connection. Its server clock may start again at 0, so the last one's time means nothing.
void ForgetHurt();

// Present thread (both PvP glues, every frame): our Link's down/dead state into the one UpWatch (gap 10), from
// coop_dbno's screen state, our Link's life and `status` (our PLAYER_STATUS). Rising: kept off for that (Local).
void SeeOurLink(std::uint8_t status, std::uint64_t server_us);
bool Rising(std::uint64_t server_us);

// The chat notices since the last call (for the chat box).
std::vector<std::string> TakeLines();

} // namespace CoopPvp
