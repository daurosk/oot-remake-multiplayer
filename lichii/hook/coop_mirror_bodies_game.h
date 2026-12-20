// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-boss-darklink-morpha-0144 phase B2, the game's side of coop_mirror_bodies.h (the rules are there):
// - our walk (coop_objects.cpp, after the boss table's Publish) tells SetOurs our own Dark Link each step: the mirror
//   entry of CoopBossNative's table (owner or copy), its place, facing, AS slot 0 and whether it lives;
// - Frame (present thread) sends it as MIRROR_BODY (the samples channel; its off on the session channel) and plans the
//   others' bodies from what OnEvent (network thread) heard;
// - coop_form_copies_game.cpp makes each planned body (Wanted) as the pack's CoopFormCopy_MiddleBoss_DarkLink through
//   the copy director and its caller places it (layer mask 0, the game's setter) and plays the sent animation by name
//   (the game's play call, its frame set when off): no move is asked of it, its own brain asks nothing.
// Off: LICHII_COOP_DARKLINK_SHOW=0, the mirror off (LICHII_COOP_DARKLINK_MIRROR=0), no session, race mode.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_mirror_bodies.h"

namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopMirrorBodiesGame {

// The switches (LICHII_COOP_DARKLINK_SHOW read once, the boss table's mirror). Any thread.
bool On();
// Frame thread (coop_objects.cpp walk): our own Dark Link this step (none: not in our walk).
void SetOurs(std::optional<CoopMirrorBodies::Ours> ours);
// Network thread (coop_hook.cpp's event loop): MIRROR_BODY, a player's leave.
void OnEvent(const coop::net::Event& event);
// Present thread, each frame, before CoopFormCopiesGame::Frame. session null: not connected.
void Frame(const std::optional<std::string>& scene, coop::host::Session* session,
           const std::optional<coop::protocol::Vec3>& our_link);
// Present thread (CoopFormCopiesGame::Frame): the bodies to show now (Frame's plan).
std::vector<CoopMirrorBodies::Show> Wanted();

}  // namespace CoopMirrorBodiesGame
