// SPDX-License-Identifier: GPL-3.0-or-later
//
// /teleport <player>, the hook's side (coop_teleport.h has the rules).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop_teleport.h"

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopTeleport {

// Any thread (the chat box): true when `text` is a command, which is then
// done here and not sent as chat. Takes the session's network lock.
bool OnChat(std::string_view text, coop::host::Session& session);

// Network thread, from the session's on_event (the network lock is held):
// answers the others' requests, and takes the answers to ours.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// Present thread, once per frame. `main_base` 0 when the game is not up;
// `session` null when not connected. `server_now_us`: the session's server clock (0: not known; Unstuck's PvP rule).
void Frame(Core::System& system, std::uint64_t main_base, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us = 0);

// design-unstuck-row-0143 (Multiplayer > Your game > Unstuck, "/unstuck"): our Link to the nearest entrance of this
// place (in a running boss fight: our spot in the boss room) by the place move, once the game's menu is closed.
// Any thread; only in a session (OnChat). False when it was not taken (no session).
bool Unstuck();
// The line the Unstuck row is held off with now ("" it can be pressed), from the last session frame's plan. Any thread.
std::string UnstuckHeld();

// Down but not out (coop_dbno_game.cpp): a spectating player comes back
// beside player `number` (`name` for the chat), as /teleport takes them
// there. Any thread. False when teleport is off in this game.
bool Beside(std::uint8_t number, std::string name, Asker asker = Asker::dbno);
// The respawn's fallback: our scene again at its entrance nearest our Link, by a
// place move to that start point (respawn-289: no load, nothing that can stay
// black); the game's map change event only when the move cannot be asked.
bool ToEntrance();
// The play-test bridge's `warp` in free play (docs/playtest.md): our scene change to `scene` at its start point `start`
// by the game's own map change event (Dm_SY_BancChangeGo), as an entrance does it, with no player to follow and no
// talk or sign needed: any scene of the start list, a boss stage included. The caller has checked the names
// (CoopTestInput::WarpProblem); `start` empty means the scene's first start point (DefaultStart). False when
// teleport is off or the map change event is off (LICHII_COOP_TELEPORT=0, LICHII_COOP_TELEPORT_EVENT=0), or there is
// no start point. rca-trial-start-warp-0144: held while our Link's actor is missing or a load runs (60 s at most) and
// over 5 s of events and menus, asked on a free frame, asked again while the game does not take it (3 asks: MapAsk).
// The caller waits for the scene (MapChangePhase). Any thread.
bool MapChange(std::string scene, std::string start);
// The last MapChange's phase when it is to that scene (none: another scene, or none asked). Any thread.
MapAsk::Phase MapChangePhase(std::string_view scene);
// A held or asked MapChange is not asked (again) after this (why: for the log): a Trial of Courage run that ends or
// goes home while its arena ask waits. Any thread.
void DropMapChange(std::string_view why);
// design-join-load-place-0142 phase 3: "Come back where I left" (Multiplayer > Settings > Game): a guest who rejoins is
// taken back to the place kept for that game. On by default (LICHII_COOP_COME_BACK=0 at the start: off). Any thread.
void SetComeBack(bool on);
// map-icons-255-4 (the --solo probe's warp SETUP-FAIL 2026-11-28 00:08): with no co-op session, Frame is not called by
// the session's frame; the solo frame (coop_hook.cpp LocalFrameOff) calls it, with `session` null, while this is true:
// a MapChange waits, its event window or a trip is open, the arrival's starter is still kept, or an arrival is watched. Present thread.
bool WantsSoloFrame();
// How the last Beside / ToEntrance went, once known: true moved (or the
// scene change asked), false not (refused, no answer, not moved, no start
// point). Nothing while not known, or asked by another (`asker`). Taken once.
std::optional<bool> TakeRespawnMove(Asker asker = Asker::dbno);

// cutscene-bleed (#197): a trip of ours is past its answer (travelling to its scene, settling there, or asking
// again): no other player's event may be asked of our game now (coop_hook.cpp drops them). Any thread.
bool Underway();

// fix-trial-age-pick-black-screen-0152: an area load of our game is on its way or arriving (LoadUnderway): the Trial of
// Courage opens no pick and holds no world meanwhile. Any thread.
bool MapUnderway();
// warp-held-softlock: a map change of ours waits to be asked or was asked (MapAsk, a trip on its way): no player takes
// our Link into their hands meanwhile. Any thread.
bool Leaving();
// carried-warp-269: the game's event request wrap (main+0xd7a820, before the game's function): true: answer "not
// taken", our Link is in another player's hands (HeldRefuses). The request is copied and asked again by us once he
// stands. `read(address, out, size)`. The game's thread.
using GuestRead = bool (*)(std::uint64_t, void*, std::size_t);
bool RefuseWhileHeld(std::string_view name, std::uint64_t arg, GuestRead read);
// The game took this event (the same wrap, after the game's function).
void NoteEventTaken(std::string_view name);
// One of the game's menus (- or + menu) is in front (the menu probe below). Any thread.
bool MenuInFront();

// teleport-load-0130: how this game tells whether one of the game's menus (- or + menu, any page) is in front; the
// module sets it once at its start (CoopHookshot's GameMenuCovers). Not set (the emulator's own build): never in front.
// The map change event is not asked while it is true (its load would wait for the menu: Local::menu). Any thread.
void SetMenuProbe(std::function<bool()> probe);

// The chat notices since the last call (for the chat box).
std::vector<std::string> TakeLines();

} // namespace CoopTeleport
