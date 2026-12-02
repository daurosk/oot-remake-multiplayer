// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the hook's side (coop_lift_player.h has the rules;
// docs/native-puppets.md "Lifting another player"). On by default since row 317 (0.13.0); LICHII_COOP_LIFT_PLAYER=0: off, nothing
// here runs, nothing is sent, and the director, the object walk and the input check are as before. Not connected
// (solo, co-op idle): nothing is watched or sent either.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "coop/host/player_reader.hpp"
#include "coop_lift_player.h"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopLiftPlayerGame {

// Any thread: the switch (on unless LICHII_COOP_LIFT_PLAYER=0, read once).
bool On();

// Network thread, from the session's on_event (the network lock is held): LIFT_ASK, LIFT_ANSWER and LIFT_PLACE.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// Present thread, once per frame, after the puppets and the object walk. `session` null when not connected.
void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us);

// Any thread (the input-off wrap): another player's Link holds ours, so our Link's own input check answers
// "off" (the game's check main+0x3025850, wrap 18).
bool OurInputOff();

// Any thread (HeldStillStep, the calc thread): row 412, our thrown Link's arc at this game frame
// (CoopLiftPlayer::FlightFrameAt): the put on the arc, then the arc's velocity given to its controller. Nothing: not
// flying (or stale, as OurInputOff).
std::optional<CoopLiftPlayer::HeldFrame> OurFlight();

// Any thread (HeldStillStep): row 412 (throw-wall-412), the flight flown now: its arc's start (the let-go's stamp, 0
// none), so the calc thread's wall cast knows a new throw from the one it cast for.
std::uint64_t OurFlightId();
// Calc thread (HeldStillStep): the game's ray met a wall on the flight `flight_id`, our Link put at `at` with speed 0.
// The present thread lets the flight go there on its next frame (Victim::WallStop). An older flight's: ignored.
void OurFlightWall(std::uint64_t flight_id, const std::array<float, 3>& at);

// Any thread (HeldStillStep): row 406, the carrier's hands our held Link is put in this frame (Victim::Carried, not
// thrown); HeldStillStep puts our Link there every game frame (row 410, CoopLiftPlayer::HeldFrameOf). Nothing: not
// held (or stale).
std::optional<std::array<float, 3>> OurHoldHands();

// Read()'s step (coop_hook.cpp): while our Link is lifted, its reading's animation is the carried pose
// (CoopLiftPlayer::CarriedAnimation), so every copy of it plays that. Off, or not lifted: unchanged.
void CarriedPose(std::optional<coop::host::PlayerReading>& reading);

// Any thread: our Link is lifted now (CarriedPose gives its reading the carried pose). Off: false.
bool Carried();
// Row 409: our real Link is hidden under our carried stand-in now (only while Carried). Any thread.
bool HideRealLink();

// Break free (coop_lift_player.h Victim::Struggle): player 1's struggle bits (face buttons and the stick's four
// directions) at each pad read, from hos_coop_pad (any thread). Counts new presses only while our Link is lifted.
void NotePad(std::uint64_t struggle_bits);

} // namespace CoopLiftPlayerGame
